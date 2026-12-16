#include "../mac/PrivacyPolicy.h"
#include <assert.h>
#include <string.h>

static PrivacyDisplay makeVirtual(uint32_t id, uint32_t serial, CGRect bounds) {
    return (PrivacyDisplay){
        .id = id,
        .vendor = FROSTLIGHT_VIRTUAL_VENDOR,
        .product = FROSTLIGHT_VIRTUAL_PRODUCT,
        .serial = serial,
        .mirrors = 0,
        .online = true,
        .active = true,
        .asleep = false,
        .bounds = bounds,
    };
}

static PrivacyDisplay makePhysical(uint32_t id, CGRect bounds) {
    return (PrivacyDisplay){
        .id = id,
        .vendor = 0x10ac,
        .product = 0xa0b1,
        .serial = 12345,
        .mirrors = 0,
        .online = true,
        .active = true,
        .asleep = false,
        .bounds = bounds,
    };
}

static void testDisplayClassification(void) {
    PrivacyDisplay persistent = makeVirtual(10, FROSTLIGHT_SERIAL_PERSISTENT, CGRectMake(0, 0, 1440, 932));
    PrivacyDisplay temp = makeVirtual(11, FROSTLIGHT_SERIAL_TEMP, CGRectMake(1440, 0, 1920, 1080));
    PrivacyDisplay bench = makeVirtual(12, FROSTLIGHT_SERIAL_BENCH, CGRectMake(0, 0, 1440, 900));
    PrivacyDisplay phys = makePhysical(20, CGRectMake(-1920, 0, 1920, 1080));

    assert(privacyIsFrostlightVirtual(persistent, 0));
    assert(privacyIsFrostlightVirtual(temp, 0));
    assert(!privacyIsFrostlightVirtual(bench, 0));
    assert(!privacyIsFrostlightVirtual(phys, 0));
    // Session virtual ID overrides vendor/serial lookup if needed.
    assert(privacyIsFrostlightVirtual(bench, 12));
    assert(!privacyIsFrostlightVirtual((PrivacyDisplay){0}, 0));
}

static void testCurtainPlanning(void) {
    PrivacyCurtainPlan plan;

    // Persistent virtual display + 2 physical monitors (negative and positive coordinates).
    PrivacyDisplay multi[] = {
        makeVirtual(100, FROSTLIGHT_SERIAL_PERSISTENT, CGRectMake(0, 0, 1440, 932)),
        makePhysical(201, CGRectMake(1440, 0, 2560, 1440)),
        makePhysical(202, CGRectMake(-1920, -200, 1920, 1080)),
    };
    assert(privacyPlanCurtains(multi, 3, 100, 0, &plan) == PrivacyTopologyOk);
    assert(plan.primaryVirtualID == 100);
    assert(plan.count == 2);
    assert(plan.ids[0] == 201 && CGRectEqualToRect(plan.bounds[0], multi[1].bounds));
    assert(plan.ids[1] == 202 && CGRectEqualToRect(plan.bounds[1], multi[2].bounds));

    // Headless Mac mini (0 physical monitors, 1 virtual display): still valid!
    PrivacyDisplay headless[] = {multi[0]};
    assert(privacyPlanCurtains(headless, 1, 100, 0, &plan) == PrivacyTopologyOk);
    assert(plan.primaryVirtualID == 100);
    assert(plan.count == 0);

    // Physical main display requested in main mode -> rejected.
    assert(privacyPlanCurtains(multi, 3, 201, 0, &plan) == PrivacyTopologyTargetIsPhysical);

    // No virtual display at all -> rejected.
    PrivacyDisplay physOnly[] = {multi[1], multi[2]};
    assert(privacyPlanCurtains(physOnly, 2, 0, 0, &plan) == PrivacyTopologyNoVirtualDisplay);
    assert(privacyPlanCurtains(physOnly, 2, 201, 0, &plan) == PrivacyTopologyTargetIsPhysical);

    // Physical display mirroring virtual display -> rejected conservatively.
    PrivacyDisplay mirrorVirt[] = {multi[0], multi[1]};
    mirrorVirt[1].mirrors = 100;
    assert(privacyPlanCurtains(mirrorVirt, 2, 100, 0, &plan) == PrivacyTopologyMirrorsVirtual);

    // Virtual display mirroring physical display -> rejected conservatively.
    PrivacyDisplay virtMirrorsPhys[] = {multi[0], multi[1]};
    virtMirrorsPhys[0].mirrors = 201;
    assert(privacyPlanCurtains(virtMirrorsPhys, 2, 0, 0, &plan) == PrivacyTopologyMirrorsVirtual);

    // Two physical displays mirroring each other -> primary physical covered.
    PrivacyDisplay physMirror[] = {multi[0], multi[1], multi[2]};
    physMirror[2].mirrors = 201;
    assert(privacyPlanCurtains(physMirror, 3, 100, 0, &plan) == PrivacyTopologyOk);
    assert(plan.count == 1 && plan.ids[0] == 201);

    // Physical mirroring an asleep/uncovered physical display -> incomplete coverage.
    physMirror[1].active = false;
    physMirror[1].asleep = true;
    assert(privacyPlanCurtains(physMirror, 3, 100, 0, &plan) == PrivacyTopologyCoverageIncomplete);

    // Physical display with invalid empty bounds -> rejected.
    PrivacyDisplay badBounds[] = {multi[0], makePhysical(205, CGRectZero)};
    assert(privacyPlanCurtains(badBounds, 2, 100, 0, &plan) == PrivacyTopologyInvalidPhysicalBounds);

    // Deeply asleep inactive physical display skipped initially.
    PrivacyDisplay asleepPhys[] = {multi[0], multi[1]};
    asleepPhys[1].active = false;
    asleepPhys[1].asleep = true;
    assert(privacyPlanCurtains(asleepPhys, 2, 100, 0, &plan) == PrivacyTopologyOk);
    assert(plan.count == 0);
}

static void testTopologyChanges(void) {
    PrivacyCurtainPlan active, next;
    PrivacyDisplay initial[] = {
        makeVirtual(100, FROSTLIGHT_SERIAL_TEMP, CGRectMake(0, 0, 1440, 900)),
        makePhysical(201, CGRectMake(1440, 0, 2560, 1440)),
    };
    assert(privacyPlanCurtains(initial, 2, 100, 100, &active) == PrivacyTopologyOk);

    // Virtual display resizes (--virtual follow resize) -> allowed.
    PrivacyDisplay resizedVirt[] = {
        makeVirtual(100, FROSTLIGHT_SERIAL_TEMP, CGRectMake(0, 0, 1920, 1200)),
        makePhysical(201, CGRectMake(1920, 0, 2560, 1440)),
    };
    assert(privacyValidateChange(&active, resizedVirt, 2, 100, 100, &next) == PrivacyTopologyOk);
    assert(next.count == 1 && next.ids[0] == 201 && next.bounds[0].origin.x == 1920);

    // Physical display unplugged/goes asleep -> allowed (0 physical screens exposed).
    PrivacyDisplay unplugged[] = {resizedVirt[0]};
    assert(privacyValidateChange(&active, unplugged, 1, 100, 100, &next) == PrivacyTopologyOk);
    assert(next.count == 0);

    // New physical monitor plugged in -> conservative lock!
    PrivacyDisplay added[] = {
        initial[0],
        initial[1],
        makePhysical(202, CGRectMake(-1920, 0, 1920, 1080)),
    };
    assert(privacyValidateChange(&active, added, 3, 100, 100, &next) == PrivacyTopologyPhysicalAdded);

    // Previously asleep physical monitor wakes up while active had 0 curtains -> conservative lock!
    PrivacyCurtainPlan zeroActive;
    assert(privacyPlanCurtains(unplugged, 1, 100, 100, &zeroActive) == PrivacyTopologyOk);
    assert(privacyValidateChange(&zeroActive, initial, 2, 100, 100, &next) ==
           PrivacyTopologyPhysicalAdded);

    // Virtual display lost -> conservative lock!
    PrivacyDisplay lostVirt[] = {initial[1]};
    assert(privacyValidateChange(&active, lostVirt, 1, 100, 100, &next) ==
           PrivacyTopologyVirtualLost);

    // Session's virtual display asleep even if another virtual exists -> lost!
    PrivacyDisplay asleepVirt[] = {
        initial[0],
        makeVirtual(101, FROSTLIGHT_SERIAL_PERSISTENT, CGRectMake(4000, 0, 1440, 932)),
        initial[1],
    };
    asleepVirt[0].asleep = true;
    assert(privacyValidateChange(&active, asleepVirt, 3, 0, 100, &next) ==
           PrivacyTopologyVirtualLost);
}

static void testGeometryAndCoverage(void) {
    CGRect display = CGRectMake(1440, 0, 2560, 1440);
    assert(privacyCurtainCoversDisplay(display, display));
    assert(privacyCurtainCoversDisplay(CGRectMake(1440.5, 0.5, 2559.0, 1439.0), display));
    assert(!privacyCurtainCoversDisplay(CGRectMake(1440, 0, 2500, 1440), display));
    assert(!privacyCurtainCoversDisplay(CGRectZero, display));

    PrivacyDisplay layout[] = {
        makeVirtual(100, FROSTLIGHT_SERIAL_PERSISTENT, CGRectMake(0, 0, 1440, 932)),
        makePhysical(201, CGRectMake(1440, 0, 2560, 1440)),
    };
    // Fully on virtual display.
    assert(privacyRectOnVirtual(CGRectMake(50, 50, 800, 600), layout, 2, 0));
    // Straddling virtual and physical -> rejected!
    assert(!privacyRectOnVirtual(CGRectMake(1000, 50, 800, 600), layout, 2, 0));
    // Fully on physical -> rejected!
    assert(!privacyRectOnVirtual(CGRectMake(1500, 50, 800, 600), layout, 2, 0));
    // Off-screen empty -> rejected!
    assert(!privacyRectOnVirtual(CGRectZero, layout, 2, 0));
}

static void testInputClassification(void) {
    const int64_t tag = 0x51a9c3d4e5f60718LL;
    PrivacyInputTracker tracker = {.remoteTag = tag, .hostPid = 4242};

    // Remote events (matching tag + host PID or 0) are ignored.
    assert(privacyClassifyEvent(&tracker, PrivacyEventKey, tag, 4242, 0, 0, 10.0) ==
           PrivacyInputIgnore);
    assert(privacyClassifyEvent(&tracker, PrivacyEventButton, tag, 4242, 0, 0, 10.1) ==
           PrivacyInputIgnore);
    assert(privacyClassifyEvent(&tracker, PrivacyEventScroll, tag, 0, 0, 0, 10.2) ==
           PrivacyInputIgnore);
    assert(privacyClassifyEvent(&tracker, PrivacyEventMove, tag, 4242, 100.0, 100.0, 10.3) ==
           PrivacyInputIgnore);

    // Event with matching tag from another PID -> rejected (triggers lock!).
    assert(privacyClassifyEvent(&tracker, PrivacyEventKey, tag, 9999, 0, 0, 10.4) ==
           PrivacyInputTriggerLock);

    // Local hardware keyboard, button, scroll -> immediate lock!
    assert(privacyClassifyEvent(&tracker, PrivacyEventKey, 0, 0, 0, 0, 10.5) ==
           PrivacyInputTriggerLock);
    assert(privacyClassifyEvent(&tracker, PrivacyEventButton, 0, 0, 0, 0, 10.6) ==
           PrivacyInputTriggerLock);
    assert(privacyClassifyEvent(&tracker, PrivacyEventScroll, 0, 0, 0, 0, 10.7) ==
           PrivacyInputTriggerLock);

    // Zero-delta WindowServer housekeeping moves do not false-trigger.
    assert(privacyClassifyEvent(&tracker, PrivacyEventMove, 0, 0, 0.0, 0.0, 11.0) ==
           PrivacyInputIgnore);

    // Tiny sub-threshold jitter resets after >1.5s idle.
    assert(privacyClassifyEvent(&tracker, PrivacyEventMove, 0, 0, 2.0, 1.0, 12.0) ==
           PrivacyInputIgnore);
    assert(privacyClassifyEvent(&tracker, PrivacyEventMove, 0, 0, 2.0, 1.0, 14.0) ==
           PrivacyInputIgnore);
    // Real continuous local pointer movement exceeding threshold triggers lock.
    assert(privacyClassifyEvent(&tracker, PrivacyEventMove, 0, 0, 3.0, 4.0, 14.1) ==
           PrivacyInputTriggerLock);

    // Event tap disabled by macOS / user -> conservative lock!
    assert(privacyClassifyEvent(&tracker, PrivacyEventTapDisabled, tag, 4242, 0, 0, 15.0) ==
           PrivacyInputTriggerLock);
}

static void testLifecycle(void) {
    PrivacyLifecycle lc = {0};
    assert(!privacyRequestEnd(&lc, PrivacyEndDisconnect, 1.0, LockUnlocked));
    assert(!privacyCanFinishTeardown(&lc, LockUnknown, 1.0));
    assert(privacyBegin(&lc));
    assert(!privacyBegin(&lc));
    assert(privacyRequestEnd(&lc, PrivacyEndLocalInput, 10, LockUnlocked));
    assert(lc.lockRequested && lc.outcome == LockPending);
    assert(!privacyRequestEnd(&lc, PrivacyEndDisconnect, 10.1, LockUnknown));
    assert(lc.reason == PrivacyEndLocalInput);
    assert(!privacyCanFinishTeardown(&lc, LockUnlocked, 10.5));
    assert(privacyCanFinishTeardown(&lc, LockConfirmed, 10.6));
    assert(lc.outcome == LockVerified);

    // A stale notification can never confirm a lock. A changed observation
    // between notification and teardown must initiate a new request.
    for (LockObservation observed = LockUnknown; observed <= LockConfirmed; observed++) {
        PrivacyLifecycle hint = {0};
        assert(privacyBegin(&hint));
        assert(privacyRequestEnd(&hint, PrivacyEndAlreadyLocked, 20, observed));
        assert(hint.lockRequested == (observed != LockConfirmed));
        assert(privacyCanFinishTeardown(&hint, observed, 20.1) == (observed == LockConfirmed));
        assert(privacyCanFinishTeardown(&hint, observed, 22));
        assert(hint.outcome == (observed == LockConfirmed ? LockVerified :
                                observed == LockUnlocked ? LockFailed : LockUnverified));
    }
    assert(!privacyHeartbeatExpired(20, 0, 0));
    assert(privacyHeartbeatExpired(21, 0, 0));
    assert(!privacyHeartbeatExpired(30, 0, 29));
    assert(privacyHeartbeatExpired(38, 0, 29));
    assert(!privacyWorkerLost(14, 10));
    assert(privacyWorkerLost(14.1, 10));
    assert(strlen(privacyEndMessage(PrivacyEndLocalInput)) > 0);
    assert(strlen(privacyEndMessage(PrivacyEndDisconnect)) > 0);
}

int main(void) {
    testDisplayClassification();
    testCurtainPlanning();
    testTopologyChanges();
    testGeometryAndCoverage();
    testInputClassification();
    testLifecycle();
    return 0;
}
