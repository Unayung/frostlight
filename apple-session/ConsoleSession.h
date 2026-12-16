#pragma once
#import <Cocoa/Cocoa.h>
#import <SystemConfiguration/SystemConfiguration.h>
#include <unistd.h>
#import <IOKit/IOKitLib.h>
#include <sys/stat.h>
#include <pwd.h>

// On an unlocked Mac the lock key can be absent. Absence alone says nothing.
// Require the logged-in console owner, a stable GUI audit ID and an active
// regular foreground app, with no remaining lock timestamp or secure input.
static id lockValue(id flag, bool loginWindow, bool foreground, bool uncertain) {
    if (loginWindow || [flag isEqual:@YES])
        return @YES;
    if (!foreground || uncertain || (flag && ![flag isEqual:@NO]))
        return NSNull.null;
    return @NO;
}

// A disconnected secondary desktop can remain in SystemConfiguration even
// after logout. Accept only its surviving on-console row, independently
// corroborated by Quartz, the device owner and the sole live kernel session.
static bool matchesSeat(NSDictionary *row, NSString *user, NSNumber *uid, NSNumber *sid) {
    return [row isKindOfClass:NSDictionary.class] &&
        row[(__bridge id)kCGSessionOnConsoleKey] == (__bridge id)kCFBooleanTrue &&
        [row[(__bridge id)kCGSessionUserIDKey] isEqual:uid] &&
        [row[(__bridge id)kCGSessionUserNameKey] isEqual:user] &&
        [row[@"kCGSSessionAuditIDKey"] isEqual:sid];
}

static bool soleSeat(NSArray *saved, NSArray *live, NSString *user, NSNumber *uid,
                     NSNumber *sid, NSNumber *stale) {
    if (![saved isKindOfClass:NSArray.class] || saved.count != 2 ||
        ![live isKindOfClass:NSArray.class] || live.count != 1 ||
        ![sid isKindOfClass:NSNumber.class] || sid.longLongValue <= 0 ||
        ![user isKindOfClass:NSString.class] || !user.length ||
        !matchesSeat(live[0],user,uid,sid) || [stale isEqual:uid] ||
        live[0][(__bridge id)kCGSessionLoginDoneKey] != (__bridge id)kCFBooleanTrue)
        return false;
    NSDictionary *other = saved[0];
    return [other isKindOfClass:NSDictionary.class] &&
        [other[(__bridge id)kCGSessionUserIDKey] isEqual:stale] &&
        other[(__bridge id)kCGSessionOnConsoleKey] == (__bridge id)kCFBooleanFalse &&
        [other[@"kCGSSessionAuditIDKey"] longLongValue] > 0 &&
        ![other[@"kCGSSessionAuditIDKey"] isEqual:sid] &&
        matchesSeat(saved[1],user,uid,sid);
}

static bool survivingSeat(NSDictionary *gui, uid_t stale) {
    struct stat dev;
    uid_t me = geteuid();
    struct passwd *pw = getpwuid(me);
    if (!pw || me < 500 || stale < 500 || stale == (uid_t)-1 || stale == me ||
        lstat("/dev/console",&dev) || !S_ISCHR(dev.st_mode) || dev.st_uid != me)
        return false;
    NSString *user = [NSString stringWithUTF8String:pw->pw_name];
    NSNumber *sid = gui[@"kCGSSessionAuditIDKey"];
    if (!matchesSeat(gui,user,@(me),sid)) return false;
    NSString *key = CFBridgingRelease(SCDynamicStoreKeyCreateConsoleUser(NULL));
    NSDictionary *record = CFBridgingRelease(SCDynamicStoreCopyValue(NULL,(__bridge CFStringRef)key));
    if (![record[@"UID"] isEqual:@(stale)]) return false;
    io_registry_entry_t root = IORegistryGetRootEntry(kIOMainPortDefault);
    if (!root) return false;
    NSArray *live = CFBridgingRelease(IORegistryEntryCreateCFProperty(root,CFSTR("IOConsoleUsers"),NULL,0));
    IOObjectRelease(root);
    return soleSeat(record[@"SessionInfo"],live,user,@(me),sid,@(stale));
}

static NSDictionary *consoleSession(pid_t *loginPID) {
    NSDictionary *s = CFBridgingRelease(CGSessionCopyCurrentDictionary());
    uid_t uid = (uid_t)-1;
    NSString *user = CFBridgingRelease(SCDynamicStoreCopyConsoleUser(NULL, &uid, NULL));
    NSNumber *sid = s[@"kCGSSessionAuditIDKey"];
    if (uid != geteuid() && survivingSeat(s,uid)) {
        uid = geteuid();
        user = s[(__bridge id)kCGSessionUserNameKey];
    }
    bool console = [s[(__bridge id)kCGSessionOnConsoleKey] boolValue] &&
        [s[(__bridge id)kCGSessionLoginDoneKey] boolValue] && uid == geteuid() &&
        [s[(__bridge id)kCGSessionUserIDKey] isEqual:@(uid)] &&
        [s[(__bridge id)kCGSessionUserNameKey] isEqual:user] && sid.longLongValue > 0;
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    bool login = [front.bundleIdentifier isEqual:@"com.apple.loginwindow"];
    bool foreground = console && front && !login && front.active &&
                      front.activationPolicy == NSApplicationActivationPolicyRegular;
    id flag = s[@"CGSSessionScreenIsLocked"];
    bool uncertain = s[@"CGSSessionScreenLockedTime"] || [s[@"kCGSSessionSecureInputPID"] intValue];
    pid_t securePID = [s[@"kCGSSessionSecureInputPID"] intValue];
    bool secureLogin = login && console && [flag isEqual:@YES] && securePID > 0 &&
        front.processIdentifier == securePID && front.active &&
        [front.executableURL.path hasPrefix:@"/System/Library/CoreServices/loginwindow.app/"];
    if (loginPID)
        *loginPID = secureLogin ? securePID : 0;
    return @{@"secure_login":@(secureLogin), @"user":user ?: NSNull.null, @"session_id":sid ?: NSNull.null, @"console":@(console),
             @"foreground":@(foreground), @"locked":lockValue(flag, login, foreground, uncertain),
             @"lock_confirmed":@([flag isEqual:@YES]), @"lock_flag_present":@((bool)(flag != nil))};
}
