#import "Host.h"
#import "WindowGeometry.h"
#import <ScreenCaptureKit/ScreenCaptureKit.h>

// Correlate Accessibility windows with ScreenCaptureKit IDs. If this private
// lookup is unavailable, keep capture read-only rather than guessing by title.
extern AXError _AXUIElementGetWindow(AXUIElementRef, CGWindowID *) __attribute__((weak_import));

static CGWindowID selected;
static NSRunningApplication *owner;
static AXUIElementRef app, window;
static CGRect bounds;
static NSSet<NSNumber *> *secondary;
static CGRect groupDisplay;
static bool resolving, wasFocused;
static CGWindowID modal;

static id attribute(AXUIElementRef element, CFStringRef key) {
    CFTypeRef value = NULL;
    if (!element || AXUIElementCopyAttributeValue(element, key, &value) != kAXErrorSuccess)
        return nil;
    return CFBridgingRelease(value);
}

static CGWindowID identifier(AXUIElementRef element) {
    CGWindowID wid = 0;
    if (!element || !_AXUIElementGetWindow || _AXUIElementGetWindow(element, &wid) != kAXErrorSuccess)
        return 0;
    return wid;
}

static void attachInput(void) {
    app = AXUIElementCreateApplication(owner.processIdentifier);
    AXUIElementSetMessagingTimeout(app, 0.2);
    for (id candidate in attribute(app, kAXWindowsAttribute)) {
        AXUIElementRef element = (__bridge AXUIElementRef)candidate;
        if (identifier(element) == selected) {
            window = (AXUIElementRef)CFRetain(element);
            break;
        }
    }
}

static bool included(AXUIElementRef element) {
    CGWindowID wid = identifier(element);
    @synchronized(owner) {
        if (wid == selected || [secondary containsObject:@(wid)])
            return true;
    }
    // An attached sheet has its own AX window ID, even when it is drawn
    // inline by ScreenCaptureKit and has no separate shareable window.
    if ([attribute(element, kAXRoleAttribute) isEqual:@"AXSheet"])
        return identifier((__bridge AXUIElementRef)attribute(element, kAXParentAttribute)) == selected;
    return false;
}

static bool acceptsKeys(void) {
    return window && !owner.terminated &&
           included((__bridge AXUIElementRef)attribute(app, kAXFocusedWindowAttribute));
}

static bool focused(void) { return owner.active && acceptsKeys(); }

bool inputFocused(void) { return frostlightControlsReady() && (!selected || focused()); }

void focusWindow(void) {
    if (!window)
        return;
    dispatch_sync(dispatch_get_main_queue(), ^{
        if (!frostlightControlsReady() || owner.terminated || identifier(window) != selected)
            return;
        [owner activateWithOptions:0];
        AXUIElementSetAttributeValue(window, kAXMainAttribute, kCFBooleanTrue);
        AXUIElementPerformAction(window, kAXRaiseAction);
    });
    // AppKit completes activation asynchronously. Wait on the input queue
    // so a drop followed immediately by paste reaches the intended window.
    for (int i = 0; i < 12 && !focused(); i++)
        [NSThread sleepForTimeInterval:0.01];
}

static bool serverFrame(CGRect *rect) {
    NSArray *rows =
        CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, selected));
    NSDictionary *row = rows.firstObject;
    return !owner.terminated &&
           [row[(__bridge id)kCGWindowOwnerPID] intValue] == owner.processIdentifier &&
           CGRectMakeWithDictionaryRepresentation(
               (__bridge CFDictionaryRef)row[(__bridge id)kCGWindowBounds], rect);
}

static CGRect windowArea(CGRect current) {
    CGDirectDisplayID displays[32], chosen = 0;
    uint32_t count = 0;
    if (CGGetDisplaysWithRect(current, 32, displays, &count) != kCGErrorSuccess)
        return CGRectZero;
    CGRect area = CGRectZero;
    CGFloat best = 0;
    for (uint32_t i = 0; i < count; i++) {
        CGRect display = CGDisplayBounds(displays[i]);
        CGRect overlap = CGRectIntersection(current, display);
        if (CGRectIsEmpty(overlap))
            continue;
        CGFloat score = overlap.size.width * overlap.size.height;
        if (score > best) {
            best = score;
            chosen = displays[i];
            area = display;
        }
    }
    for (NSScreen *screen in NSScreen.screens)
        if ([screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == chosen)
            return windowWorkArea(area, screen.frame, screen.visibleFrame);
    return area;
}

static bool elementFrame(AXUIElementRef element, CGRect *frame) {
    id pos = attribute(element, kAXPositionAttribute);
    id size = attribute(element, kAXSizeAttribute);
    return pos && size &&
           AXValueGetValue((__bridge AXValueRef)pos, kAXValueCGPointType, &frame->origin) &&
           AXValueGetValue((__bridge AXValueRef)size, kAXValueCGSizeType, &frame->size) &&
           !CGRectIsEmpty(*frame);
}

static bool windowFrame(CGRect *frame) { return elementFrame(window, frame); }

static CGRect popupRect(CGRect server) {
    if (!window)
        return server;
    AXUIElementRef system = AXUIElementCreateSystemWide();
    AXUIElementSetMessagingTimeout(system, 0.05);
    AXUIElementRef hit = NULL;
    AXError err = AXUIElementCopyElementAtPosition(system, CGRectGetMidX(server),
                                                   CGRectGetMidY(server), &hit);
    CFRelease(system);
    if (err != kAXErrorSuccess || !hit)
        return server;
    CGRect best = CGRectZero;
    AXUIElementRef current = hit;
    for (int depth = 0; current && depth < 8; depth++) {
        pid_t pid = 0;
        if (AXUIElementGetPid(current, &pid) == kAXErrorSuccess &&
            pid == owner.processIdentifier) {
            NSString *role = attribute(current, kAXRoleAttribute);
            CGRect frame;
            if (([role isEqual:@"AXMenu"] || [role isEqual:@"AXPopover"]) &&
                elementFrame(current, &frame) &&
                CGRectContainsRect(CGRectInset(server, -1, -1), frame))
                best = frame;
        }
        id next = attribute(current, kAXParentAttribute);
        CFRelease(current);
        current = next ? (AXUIElementRef)CFRetain((__bridge CFTypeRef)next) : NULL;
    }
    if (current)
        CFRelease(current);
    return popupBounds(server, best);
}

static void setWindowValue(CFStringRef key, AXValueType type, const void *data) {
    if (!frostlightControlsReady())
        return;
    AXValueRef value = AXValueCreate(type, data);
    if (value) {
        AXUIElementSetAttributeValue(window, key, value);
        CFRelease(value);
    }
}

static void fitMirror(CGSize requested) {
    Boolean resizable = false;
    CGRect current;
    if (identifier(window) != selected || [attribute(window, CFSTR("AXFullScreen")) boolValue] ||
        AXUIElementIsAttributeSettable(window, kAXSizeAttribute, &resizable) != kAXErrorSuccess ||
        !resizable || !windowFrame(&current))
        return;
    CGRect server;
    if (!serverFrame(&server) || CGRectIsEmpty(server))
        return;
    CGRect area = accessibilityArea(windowArea(server), server, current);
    if (CGRectIsEmpty(area))
        return;
    CGSize wanted = fitWindow(requested, area);
    CGSize size = wanted;
    for (int pass = 0; pass < 2; pass++) {
        // macOS can limit growth to the space below and right of the origin.
        CGPoint origin = windowOrigin(current.origin, size, area);
        if (!CGPointEqualToPoint(origin, current.origin))
            setWindowValue(kAXPositionAttribute, kAXValueCGPointType, &origin);
        if (CGSizeEqualToSize(current.size, size))
            return;
        setWindowValue(kAXSizeAttribute, kAXValueCGSizeType, &size);
        if (!windowFrame(&current))
            return;
        size = constrainedWindow(wanted, current.size, area);
    }
}

bool resizeWindow(int w, int h) {
    if (!selected)
        return false;
    if (window)
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!frostlightControlsReady())
                return;
            fitMirror(CGSizeMake(w / 2., h / 2.));
        });
    return true;
}

CGRect inputBounds(CGDirectDisplayID display) {
    if (!selected)
        return CGDisplayBounds(display);
    @synchronized(owner) {
        return bounds;
    }
}

// Keys go directly to the verified process. Pointer clicks need macOS hit
// testing, so verify the actual topmost AX window before posting a press.
bool deliverInput(CGEventRef event, uint8_t kind, bool down) {
    if (!selected) {
        CGEventPost(kCGHIDEventTap, event);
        return true;
    }
    if (!window || owner.terminated)
        return false;
    bool release = (kind == 'K' || kind == 'B') && !down;
    if (!release && kind == 'K') {
        if (!acceptsKeys())
            return false;
    } else if (!release && !focused()) {
        // Only an intentional press may bring the Mac window forward.
        if (kind != 'B' || !down)
            return false;
        focusWindow();
        if (!focused())
            return false;
    }
    if ((kind == 'B' && down) || kind == 'W') {
        CGPoint p = CGEventGetLocation(event);
        AXUIElementRef element = NULL;
        AXUIElementRef system = AXUIElementCreateSystemWide();
        AXUIElementCopyElementAtPosition(system, p.x, p.y, &element);
        CFRelease(system);
        bool hit = included(element) ||
                   included((__bridge AXUIElementRef)attribute(element, kAXWindowAttribute));
        pid_t pid = 0;
        if (element && AXUIElementGetPid(element, &pid) == kAXErrorSuccess &&
            pid == owner.processIdentifier) {
            NSString *role = attribute(element, kAXRoleAttribute);
            if ([role isEqual:@"AXMenuItem"] || [role isEqual:@"AXMenu"])
                hit = true;
        }
        if (element)
            CFRelease(element);
        if (!hit)
            return false;
    }
    if (!release && !frostlightControlsReady())
        return false;
    if (kind == 'K')
        CGEventPostToPid(owner.processIdentifier, event);
    else
        CGEventPost(kCGHIDEventTap, event);
    return true;
}

static CGSize pixels(CGSize points) {
    CGFloat scale = MIN(2., MAX_DIMENSION / MAX(points.width, points.height));
    return CGSizeMake(MAX(2, (int)round(points.width * scale) & ~1),
                      MAX(2, (int)round(points.height * scale) & ~1));
}

// Resolve only attached UI, never all the windows of the owning app.
// A separate normal document must stay out of this mirror.
static NSDictionary<NSNumber *, NSValue *> *companions(CGRect parent) {
    if (!window || !owner.active) {
        wasFocused = false;
        modal = 0;
        return @{};
    }
    AXUIElementRef key = (__bridge AXUIElementRef)attribute(app, kAXFocusedWindowAttribute);
    CGWindowID wid = identifier(key);
    if (wid == selected)
        modal = 0;
    else if (wid && wasFocused &&
             ([attribute(key, kAXModalAttribute) boolValue] ||
              [attribute(key, kAXRoleAttribute) isEqual:@"AXSheet"] ||
              [attribute(key, kAXSubroleAttribute) isEqual:@"AXDialog"]))
        modal = wid;
    wasFocused = wid == selected;
    if (!wasFocused && (!modal || modal != wid))
        return @{};
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    NSArray *rows = CFBridgingRelease(CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenAboveWindow | kCGWindowListExcludeDesktopElements, selected));
    for (NSDictionary *row in rows) {
        if ([row[(__bridge id)kCGWindowOwnerPID] intValue] != owner.processIdentifier)
            continue;
        NSNumber *number = row[(__bridge id)kCGWindowNumber];
        int layer = [row[(__bridge id)kCGWindowLayer] intValue];
        CGRect rect;
        if (!CGRectMakeWithDictionaryRepresentation(
                (__bridge CFDictionaryRef)row[(__bridge id)kCGWindowBounds], &rect) ||
            CGRectIsEmpty(rect) || [row[(__bridge id)kCGWindowAlpha] doubleValue] <= 0)
            continue;
        if (number.unsignedIntValue == modal)
            result[number] = [NSValue valueWithRect:rect];
        else if (layer >= kCGPopUpMenuWindowLevel && CGRectIntersectsRect(parent, rect))
            result[number] = [NSValue valueWithRect:popupRect(rect)];
    }
    return result;
}

static void setGeometry(CGRect rect, SCContentFilter *filter) {
    if (filter || !CGRectEqualToRect(rect, bounds))
        frostlightGeometryChanged();
    CGSize prior = bounds.size;
    @synchronized(owner) {
        bounds = rect;
    }
    CGRect crop = CGRectIsEmpty(groupDisplay)
                      ? CGRectZero
                      : CGRectOffset(rect, -groupDisplay.origin.x, -groupDisplay.origin.y);
    updateGroup(filter, crop);
    if (!CGSizeEqualToSize(prior, rect.size)) {
        CGSize size = pixels(rect.size);
        resizeCapture(size.width, size.height);
    }
}

static void trackGroup(CGRect parent) {
    NSDictionary *extras = companions(parent);
    NSSet *ids = [NSSet setWithArray:extras.allKeys];
    if (resolving)
        return;
    if ([ids isEqualToSet:secondary]) {
        CGRect rect = parent;
        for (NSValue *value in extras.allValues)
            rect = CGRectUnion(rect, value.rectValue);
        if (!CGRectIsEmpty(groupDisplay))
            rect = groupCaptureRect(rect, groupDisplay);
        setGeometry(rect, nil);
        return;
    }
    resolving = true;
    [SCShareableContent
        getShareableContentExcludingDesktopWindows:YES
                               onScreenWindowsOnly:YES
                                 completionHandler:^(SCShareableContent *content, NSError *error) {
                                     dispatch_async(dispatch_get_main_queue(), ^{
                                         resolving = false;
                                         if (error || owner.terminated)
                                             return;
                                         SCWindow *base = nil;
                                         NSMutableArray *windows = [NSMutableArray array];
                                         for (SCWindow *w in content.windows) {
                                             if (w.owningApplication.processID !=
                                                 owner.processIdentifier)
                                                 continue;
                                             if (w.windowID == selected)
                                                 base = w;
                                             else if ([ids containsObject:@(w.windowID)])
                                                 [windows addObject:w];
                                         }
                                         if (!base || windows.count != ids.count)
                                             return;
                                         CGRect rect = base.frame;
                                         SCContentFilter *filter = nil;
                                         if (!ids.count) {
                                             groupDisplay = CGRectZero;
                                             filter = [[SCContentFilter alloc]
                                                 initWithDesktopIndependentWindow:base];
                                         } else {
                                             for (SCWindow *w in windows) {
                                                 NSValue *tight = extras[@(w.windowID)];
                                                 rect = CGRectUnion(rect, tight ? tight.rectValue : w.frame);
                                             }
                                             [windows addObject:base];
                                             SCDisplay *bestDisplay = nil;
                                             CGFloat bestOverlap = 0;
                                             for (SCDisplay *display in content.displays) {
                                                 if (CGRectContainsRect(display.frame, rect)) {
                                                     bestDisplay = display;
                                                     break;
                                                 }
                                                 CGRect overlap = CGRectIntersection(display.frame, base.frame);
                                                 CGFloat area = CGRectIsEmpty(overlap)
                                                                    ? 0
                                                                    : overlap.size.width * overlap.size.height;
                                                 if (area > bestOverlap) {
                                                     bestOverlap = area;
                                                     bestDisplay = display;
                                                 }
                                             }
                                             if (bestDisplay) {
                                                 groupDisplay = bestDisplay.frame;
                                                 rect = groupCaptureRect(rect, groupDisplay);
                                                 filter =
                                                     [[SCContentFilter alloc] initWithDisplay:bestDisplay
                                                                             includingWindows:windows];
                                                 filter.includeMenuBar = NO;
                                             }
                                         }
                                         if (!filter)
                                             return;
                                         @synchronized(owner) {
                                             secondary = ids;
                                         }
                                         setGeometry(rect, filter);
                                     });
                                 }];
}

void trackWindow(void) {
    CGRect rect;
    if (!serverFrame(&rect)) {
        privacyStop();
        sendPacket([NSData dataWithBytes:"END1" length:4]);
        frostlightWindowClosedExit();
    }
    if (CGRectIsEmpty(rect))
        return;
    if (frostlightPrivacyReady() && !privacyWindowOnVirtual(rect))
        fail(@"Privacy session ended because the window left the virtual display.");
    trackGroup(rect);
}

static bool moveWindowToArea(CGRect area) {
    CGRect current;
    if (!frostlightPrivacyReady() || !window || CGRectIsEmpty(area) || identifier(window) != selected ||
        [attribute(window, CFSTR("AXFullScreen")) boolValue] || !windowFrame(&current))
        return false;
    CGSize size = fitWindow(current.size, area);
    CGPoint origin = windowOrigin(area.origin, size, area);
    setWindowValue(kAXPositionAttribute, kAXValueCGPointType, &origin);
    Boolean resizable = false;
    if (!CGSizeEqualToSize(current.size, size) &&
        AXUIElementIsAttributeSettable(window, kAXSizeAttribute, &resizable) == kAXErrorSuccess &&
        resizable) {
        setWindowValue(kAXSizeAttribute, kAXValueCGSizeType, &size);
    }
    for (int i = 0; i < 15; i++) {
        if (windowFrame(&current) && privacyWindowOnVirtual(current)) {
            bounds = current;
            return true;
        }
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
    }
    return false;
}

void startWindow(SCWindow *target, int rate, bool allowed, bool privateMode) {
    selected = target.windowID;
    owner = [NSRunningApplication
        runningApplicationWithProcessIdentifier:target.owningApplication.processID];
    if (!owner)
        fail(@"Application closed");
    secondary = [NSSet set];
    bounds = target.frame;
    if (allowed)
        attachInput();
    if (privateMode) {
        CGRect virtualArea = CGRectZero;
        NSString *error = nil;
        if (!privacyPreflight(&virtualArea, &error))
            fail(error ?: @"Privacy mode unavailable");
        protectWindowSession();
        if (!privacyWindowOnVirtual(bounds) && !moveWindowToArea(virtualArea)) {
            fail(@"Target window is on a physical display and could not be moved to the "
                 @"frostlight virtual display. Move it to frostlight Desktop or use desktop "
                 @"--virtual --private.");
        }
        if (!frostlightPrivacyReady())
            fail(@"Privacy session ended during window placement.");
    } else if (window) {
        requireOrdinaryLease();
    }
    CGSize size = pixels(bounds.size);
    bool control = window != NULL;
    sendGreeting(size.width, size.height, control, bounds.size);
    startWindowVideo(target, size.width, size.height, rate, !control);
    if (control)
        watchCursor(NO, UINT32_MAX);
    [NSTimer scheduledTimerWithTimeInterval:0.1
                                    repeats:YES
                                      block:^(NSTimer *timer __unused) {
                                          // Pongs and audio can continue indefinitely after a lock
                                          // has stopped ScreenCaptureKit from delivering pictures.
                                          if (!privateMode && privacySessionLocked()) {
                                              [timer invalidate];
                                              frostlightReconnect();
                                              return;
                                          }
                                          trackWindow();
                                      }];
    startReader(0, control);
}
