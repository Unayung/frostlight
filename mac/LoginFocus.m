#import "Bridge.h"
#import "../apple-session/ConsoleSession.h"

// Diagnostic only. Never read text, names, descriptions or selection ranges.
static id attribute(AXUIElementRef element, CFStringRef key) {
    CFTypeRef value = NULL;
    if (AXUIElementCopyAttributeValue(element, key, &value) != kAXErrorSuccess)
        return nil;
    return CFBridgingRelease(value);
}

static NSString *fieldState(id role, id subrole, id focused, id enabled) {
    if (!role || !subrole)
        return @"unavailable";
    if (![role isEqual:(__bridge NSString *)kAXTextFieldRole] ||
        ![subrole isEqual:(__bridge NSString *)kAXSecureTextFieldSubrole])
        return @"other";
    if (!focused || !enabled)
        return @"unavailable";
    return [focused isEqual:@YES] && [enabled isEqual:@YES] ? @"focused-enabled" : @"inactive";
}

static NSString *inspectLogin(pid_t pid) {
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app)
        return @"unavailable";
    AXUIElementSetMessagingTimeout(app, 0.1);
    CFTypeRef raw = NULL;
    AXError error = AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute, &raw);
    CFRelease(app);
    id target = CFBridgingRelease(raw);
    switch (error) {
    case kAXErrorSuccess: break;
    case kAXErrorNoValue: return @"no-focus";
    case kAXErrorAttributeUnsupported: return @"unsupported";
    case kAXErrorCannotComplete: return @"cannot-complete";
    case kAXErrorAPIDisabled: return @"disabled";
    default: return @"unavailable";
    }
    if (!target || CFGetTypeID((__bridge CFTypeRef)target) != AXUIElementGetTypeID())
        return @"unavailable";
    AXUIElementRef field = (__bridge AXUIElementRef)target;
    pid_t owner = 0;
    if (AXUIElementGetPid(field, &owner) != kAXErrorSuccess || owner != pid)
        return @"unavailable";
    AXUIElementSetMessagingTimeout(field, 0.1);
    return fieldState(attribute(field, kAXRoleAttribute), attribute(field, kAXSubroleAttribute),
                      attribute(field, kAXFocusedAttribute), attribute(field, kAXEnabledAttribute));
}

static NSDictionary *sample(void) {
    pid_t pid = 0;
    NSDictionary *before = consoleSession(&pid);
    bool trusted = AXIsProcessTrusted();
    NSString *state = @"not-probed";
    if (trusted && pid) {
        state = inspectLogin(pid);
        pid_t current = 0;
        NSDictionary *after = consoleSession(&current);
        if (current != pid || ![before[@"session_id"] isEqual:after[@"session_id"]])
            state = @"changed";
    }
    return @{@"locked":before[@"locked"], @"secure_login":before[@"secure_login"],
             @"ax_trusted":@(trusted), @"field":state};
}

// One snapshot at zero, otherwise emit transitions and the final sample.
void frostlightLoginFocus(uint32_t seconds) {
    @autoreleasepool {
        NSProcessInfo *clock = NSProcessInfo.processInfo;
        double start = clock.systemUptime;
        NSDictionary *last = nil;
        for (;;) {
            @autoreleasepool {
                NSDictionary *row = sample();
                double elapsed = clock.systemUptime - start;
                if (![last isEqual:row] || elapsed >= seconds) {
                    last = row;
                    NSMutableDictionary *event = [row mutableCopy];
                    event[@"elapsed_ms"] = @(llround(elapsed * 1000));
                    NSData *json = [NSJSONSerialization dataWithJSONObject:event options:0 error:NULL];
                    if (!json || fwrite(json.bytes, 1, json.length, stdout) != json.length ||
                        puts("") < 0 || fflush(stdout))
                        return;
                }
                if (elapsed >= seconds)
                    return;
                [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
            }
        }
    }
}
