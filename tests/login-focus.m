#import "../mac/LoginFocus.m"
#include <assert.h>

int main(void) {
    @autoreleasepool {
        NSString *role = (__bridge NSString *)kAXTextFieldRole;
        NSString *secure = (__bridge NSString *)kAXSecureTextFieldSubrole;
        assert([fieldState(role, secure, @YES, @YES) isEqual:@"focused-enabled"]);
        assert([fieldState(role, secure, @NO, @YES) isEqual:@"inactive"]);
        assert([fieldState(role, secure, @YES, @NO) isEqual:@"inactive"]);
        assert([fieldState(@"AXButton", secure, @YES, @YES) isEqual:@"other"]);
        assert([fieldState(role, @"AXSearchField", @YES, @YES) isEqual:@"other"]);
        assert([fieldState(role, nil, @YES, @YES) isEqual:@"unavailable"]);
        assert([fieldState(role, secure, nil, @YES) isEqual:@"unavailable"]);
        assert([fieldState(role, secure, @YES, nil) isEqual:@"unavailable"]);
    }
}
