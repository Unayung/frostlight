// Stream-worker side. The helper owns all curtains, input observation and
// lock confirmation. Local cancellation never has to write to SSH.
#import "Host.h"
#import "PrivacyChannel.h"
#import <QuartzCore/QuartzCore.h>
#include <stdatomic.h>
#include <sys/stat.h>

extern void requestPrivacyLock(void);

static int sessionLease = -1;
static int channel = -1;
static atomic_int state;
static CGEventSourceRef source;
static int64_t remoteTag;
static _Atomic double lastHeartbeat, lastCoverage;

static int acquireLease(bool exclusive, NSString **error) {
    char dir[128];
    snprintf(dir, sizeof(dir), "/tmp/beam-%u", geteuid());
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
        if (error)
            *error = @"Could not create private frostlight state directory.";
        return -1;
    }
    struct stat st;
    if (lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & 0077) != 0) {
        if (error)
            *error = @"frostlight state directory is not private.";
        return -1;
    }
    char path[160];
    snprintf(path, sizeof(path), "%s/privacy.lock", dir);
    int fd = open(path, O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        if (error)
            *error = @"Could not open frostlight privacy session lock.";
        return -1;
    }
    if (!guardLease(fd, exclusive)) {
        int saved = errno;
        close(fd);
        if (error) {
            *error = (saved == EWOULDBLOCK)
                         ? @"Another session controls this Mac. Close conflicting mirrors first."
                         : @"Could not lock frostlight privacy session.";
        }
        return -1;
    }
    return fd;
}

void requireOrdinaryLease(void) {
    if (sessionLease >= 0)
        return;
    NSString *error = nil;
    sessionLease = acquireLease(false, &error);
    if (sessionLease < 0)
        fail(error);
}

void reservePrivacy(void) {
    if (sessionLease < 0) {
        NSString *error = nil;
        sessionLease = acquireLease(true, &error);
        if (sessionLease < 0)
            fail(error);
    }
}

void frostlightPrivacyHeartbeat(void) { atomic_store(&lastHeartbeat, CACurrentMediaTime()); }

bool frostlightPrivacyReady(void) {
    return atomic_load(&state) == PrivacyStateActive &&
           CACurrentMediaTime() - atomic_load(&lastCoverage) < 2;
}

bool frostlightControlsReady(void) {
    int phase = atomic_load(&state);
    return phase == PrivacyStateInactive || frostlightPrivacyReady();
}

bool privacyInputAllowed(uint8_t kind, int down) {
    return frostlightControlsReady() || ((kind == 'K' || kind == 'B') && !down);
}

CGEventSourceRef privacyEventSource(void) { return source; }

void privacyTagEvent(CGEventRef event) {
    if (remoteTag && event)
        CGEventSetIntegerValueField(event, kCGEventSourceUserData, remoteTag);
}

static bool stopGuard(void) {
    int active = PrivacyStateActive;
    if (!atomic_compare_exchange_strong(&state, &active, PrivacyStateEnding))
        return false;
    shutdown(channel, SHUT_WR);
    return true;
}

void privacyStop(void) { stopGuard(); }

// A helper stop must also cancel a worker still resolving a cold app, before
// its input reader has started, or one blocked in a framework callback.
static void guardEnded(uint8_t reason) {
    if (!stopGuard())
        return;
    if (!reason)
        requestPrivacyLock(); // Unexpected helper loss. Coverage is no longer guaranteed.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC),
                   dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ _exit(1); });
    if (reason) {
        NSString *line = [NSString stringWithFormat:@"ERROR %s\n", privacyEndMessage(reason)];
        sendPacket([line dataUsingEncoding:NSUTF8StringEncoding]);
    }
    frostlightReconnect();
}

static void monitorGuard(void) {
    double started = CACurrentMediaTime();
    // Pulse on the worker's main run loop so a hung AppKit thread is detected.
    NSTimer *pulse = [NSTimer timerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *timer) {
        if (!frostlightPrivacyReady()) {
            guardEnded(0);
            [timer invalidate];
            return;
        }
        if (privacyHeartbeatExpired(CACurrentMediaTime(), started, atomic_load(&lastHeartbeat))) {
            guardEnded(PrivacyEndDisconnect);
            return;
        }
        if (!guardWrite(channel, GuardPulse))
            guardEnded(0);
    }];
    [NSRunLoop.mainRunLoop addTimer:pulse forMode:NSRunLoopCommonModes];
    // Independent from the main thread and the network writer.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        uint8_t message;
        while (atomic_load(&state) == PrivacyStateActive) {
            ssize_t n = recv(channel, &message, 1, 0);
            if (n < 0 && errno == EINTR)
                continue;
            if (n != 1 || message != GuardPulse) {
                guardEnded(n == 1 ? message : 0);
                return;
            }
            atomic_store(&lastCoverage, CACurrentMediaTime());
        }
    });
}

bool privacyActivate(CGDirectDisplayID target, CGDirectDisplayID temporary, NSString **error) {
    if (atomic_load(&state) != PrivacyStateInactive) {
        if (frostlightPrivacyReady())
            return true;
        *error = @"Privacy session has ended.";
        return false;
    }
    reservePrivacy();
    source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    if (!source) {
        *error = @"Privacy mode could not create a private event source.";
        return false;
    }
    while (!remoteTag)
        arc4random_buf(&remoteTag, sizeof remoteTag);
    CGEventSourceSetUserData(source, remoteTag);
    pid_t pid;
    channel = guardSpawn(NSBundle.mainBundle.executablePath.fileSystemRepresentation, sessionLease, &pid);
    GuardHello hello = {remoteTag, target, temporary};
    struct timeval timeout = {.tv_sec = 5};
    uint8_t reply[512];
    if (channel < 0 || setsockopt(channel, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) ||
        send(channel, &hello, sizeof hello, MSG_NOSIGNAL) != sizeof hello) {
        *error = @"Privacy helper could not start.";
        return false;
    }
    ssize_t n = recv(channel, reply, sizeof reply, 0);
    if (n <= 0 || reply[0] != GuardReady) {
        NSString *detail = nil;
        if (n > 0 && reply[0] >= 32)
            detail = [[NSString alloc] initWithBytes:reply length:n encoding:NSUTF8StringEncoding];
        *error = detail ?: @"Privacy helper did not confirm display coverage.";
        return false;
    }
    atomic_store(&lastCoverage, CACurrentMediaTime());
    atomic_store(&state, PrivacyStateActive);
    monitorGuard();
    return true;
}

void protectWindowSession(void) {
    NSString *error = nil;
    if (!privacyActivate(0, 0, &error))
        fail(error);
}

_Noreturn void frostlightExit(int code) {
    privacyStop();
    exit(code);
}

_Noreturn void frostlightDisconnectExit(void) { frostlightExit(0); }
_Noreturn void frostlightWindowClosedExit(void) { frostlightExit(0); }
