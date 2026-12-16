// Run the real worker side against a mock helper in a separate process.
// Never link the code that observes input, covers displays or locks the Mac.
#import "../mac/Host.h"
#import "../mac/PrivacyChannel.h"
#include <assert.h>
#include <sys/wait.h>

#define CGEventSourceCreate(...) ((CGEventSourceRef)(uintptr_t)1)
#define CGEventSourceSetUserData(...) ((void)0)
#import "../mac/PrivacySession.m"

static atomic_bool emergency;
static int blocked = -1, witness = -1;
void requestPrivacyLock(void) { atomic_store(&emergency, true); }
void frostlightReconnect(void) {}
void sendPacket(NSData *data) {
    assert(!frostlightControlsReady() && blocked >= 0);
    assert(write(blocked, data.bytes, data.length) < 0 && errno == EAGAIN);
    // Even while this callback is stuck, the helper must detect shutdown.
    char marker = 0;
    for (int i = 0; i < 100 && pread(witness, &marker, 1, 0) != 1; i++)
        usleep(1000);
    assert(marker == 'L');
}
_Noreturn void fail(NSString *message __unused) { abort(); }

// Three-process case. The middle process exits abruptly without cleanup.
// The orphan must still notice EOF and record its simulated lock request.
static int mockHelper(void) {
    GuardHello hello;
    assert(recv(GuardSocket, &hello, sizeof hello, MSG_WAITALL) == sizeof hello);
    assert(hello.tag);
    if (hello.target == 3) {
        pid_t child;
        int fd = guardSpawn(NSBundle.mainBundle.executablePath.fileSystemRepresentation,
                            GuardLease, &child);
        assert(fd >= 0);
        hello.target = 4;
        assert(write(fd, &hello, sizeof hello) == sizeof hello);
        uint8_t ready;
        assert(read(fd, &ready, 1) == 1 && ready == GuardReady);
        _exit(0);
    }
    if (hello.target == 1) {
        assert(write(GuardSocket, "Permission denied", 17) == 17);
        return 0;
    }
    assert(guardWrite(GuardSocket, GuardReady));
    if (hello.target == 2)
        return 0; // helper disappears
    uint8_t byte;
    while (read(GuardSocket, &byte, 1) == 1)
        assert(byte == GuardPulse);
    // Worker closed its end. Simulate a lock request before releasing the lease.
    assert(pwrite(GuardLease, "L", 1, 0) == 1);
    if (hello.target != 4)
        assert(guardWrite(GuardSocket, PrivacyEndDisconnect));
    return 0;
}

static void waitForHelper(void) {
    int status;
    assert(waitpid(-1, &status, 0) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        alarm(10);
        if (argc == 2 && !strcmp(argv[1], "--privacy-helper"))
            return mockHelper();
        char file[] = "/tmp/frostlight-test-XXXXXXXX";
        int first = mkstemp(file);
        int second = open(file, O_RDWR);
        assert(first >= 0 && second >= 0 && unlink(file) == 0);
        assert(guardLease(first, false) && guardLease(second, false));
        assert(flock(second, LOCK_UN) == 0 && !guardLease(second, true));
        assert(flock(first, LOCK_UN) == 0 && guardLease(second, true));
        assert(!guardLease(first, false));
        sessionLease = second; // isolated lease, never use the user's control directory
        NSString *error = nil;
        if (argc == 2 && !strcmp(argv[1], "lost")) {
            assert(privacyActivate(2, 0, &error));
            for (int i = 0; i < 100 && !atomic_load(&emergency); i++)
                usleep(10000);
            assert(atomic_load(&emergency) && !frostlightControlsReady());
            waitForHelper();
            return 0;
        }
        if (argc == 2 && !strcmp(argv[1], "denied")) {
            assert(!privacyActivate(1, 0, &error));
            assert([error isEqual:@"Permission denied"] && !frostlightPrivacyReady());
            waitForHelper();
            return 0;
        }
        if (argc == 2 && !strcmp(argv[1], "worker-death")) {
            pid_t child;
            int fd = guardSpawn(argv[0], second, &child);
            GuardHello hello = {.tag = 1, .target = 3};
            assert(fd >= 0 && write(fd, &hello, sizeof hello) == sizeof hello);
            waitForHelper();
            char marker = 0;
            for (int i = 0; i < 200 && pread(first, &marker, 1, 0) != 1; i++)
                usleep(10000);
            assert(marker == 'L');
            return 0;
        }
        assert(!frostlightPrivacyReady());
        protectWindowSession(); // same barrier used by cold launch and placement
        assert(frostlightPrivacyReady());
        protectWindowSession(); // resolution reuses the first helper
        assert(frostlightControlsReady() && !atomic_load(&emergency));
        close(sessionLease);
        assert(!guardLease(first, false)); // helper still holds it
        int network[2];
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, network));
        assert(fcntl(network[0], F_SETFL, O_NONBLOCK) == 0);
        char payload[16384] = {0};
        while (write(network[0], payload, sizeof payload) > 0) {}
        assert(errno == EAGAIN);
        blocked = network[0];
        witness = first;
        guardEnded(PrivacyEndDisconnect); // cancellation with a stalled writer
        privacyStop(); // repeated cancellation is harmless
        assert(!frostlightPrivacyReady() && !frostlightControlsReady());
        assert(!privacyInputAllowed('K', 1) && privacyInputAllowed('K', 0));
        waitForHelper();
        assert(guardLease(first, false));
        assert(!atomic_load(&emergency));
    }
}
