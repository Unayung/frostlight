#pragma once
#include <CoreGraphics/CoreGraphics.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    FROSTLIGHT_VIRTUAL_VENDOR = 0x6267,
    FROSTLIGHT_VIRTUAL_PRODUCT = 1,
    FROSTLIGHT_SERIAL_BENCH = 43,
    FROSTLIGHT_SERIAL_TEMP = 44,
    FROSTLIGHT_SERIAL_PERSISTENT = 45,
    PRIVACY_MAX_DISPLAYS = 32,
    PRIVACY_POINTER_THRESHOLD = 6,
    PRIVACY_LOCK_TIMEOUT_MS = 2000,
};

typedef struct {
    uint32_t id;
    uint32_t vendor;
    uint32_t product;
    uint32_t serial;
    uint32_t mirrors;
    bool online;
    bool active;
    bool asleep;
    CGRect bounds;
} PrivacyDisplay;

typedef enum {
    PrivacyTopologyOk = 0,
    PrivacyTopologyNoVirtualDisplay,
    PrivacyTopologyTargetIsPhysical,
    PrivacyTopologyMirrorsVirtual,
    PrivacyTopologyInvalidPhysicalBounds,
    PrivacyTopologyVirtualLost,
    PrivacyTopologyPhysicalAdded,
    PrivacyTopologyCoverageIncomplete,
} PrivacyTopologyStatus;

typedef struct {
    uint32_t ids[PRIVACY_MAX_DISPLAYS];
    CGRect bounds[PRIVACY_MAX_DISPLAYS];
    size_t count;
    uint32_t primaryVirtualID;
    CGRect primaryVirtualBounds;
} PrivacyCurtainPlan;

static inline bool privacyRectValid(CGRect r) {
    return !CGRectIsEmpty(r) && isfinite(r.origin.x) && isfinite(r.origin.y) &&
           isfinite(r.size.width) && isfinite(r.size.height) && r.size.width >= 1.0 &&
           r.size.height >= 1.0;
}

static inline bool privacyIsFrostlightVirtual(PrivacyDisplay d, uint32_t sessionVirtualID) {
    if (!d.id)
        return false;
    if (sessionVirtualID && d.id == sessionVirtualID)
        return true;
    return d.vendor == FROSTLIGHT_VIRTUAL_VENDOR && d.product == FROSTLIGHT_VIRTUAL_PRODUCT &&
           (d.serial == FROSTLIGHT_SERIAL_TEMP || d.serial == FROSTLIGHT_SERIAL_PERSISTENT);
}

static inline const PrivacyDisplay *privacyFindDisplay(const PrivacyDisplay *displays, size_t count,
                                                       uint32_t id) {
    if (!id)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        if (displays[i].id == id && displays[i].online)
            return &displays[i];
    }
    return NULL;
}

static inline bool privacyPlanContains(const PrivacyCurtainPlan *plan, uint32_t id) {
    for (size_t i = 0; i < plan->count; i++) {
        if (plan->ids[i] == id)
            return true;
    }
    return false;
}

// Plan physical display curtains conservatively.
// - At least one active, awake Frostlight virtual display must exist.
// - If requiredTargetID is non-zero, it must be an active, awake virtual display.
// - Hardware mirroring involving a virtual display (or an unknown target) is rejected.
// - Every online physical display that does not mirror another covered physical display
//   must have valid non-empty bounds and receives a curtain entry.
static inline PrivacyTopologyStatus privacyPlanCurtains(const PrivacyDisplay *displays, size_t count,
                                                        uint32_t requiredTargetID,
                                                        uint32_t sessionVirtualID,
                                                        PrivacyCurtainPlan *plan) {
    memset(plan, 0, sizeof(*plan));
    if (count > PRIVACY_MAX_DISPLAYS)
        count = PRIVACY_MAX_DISPLAYS;

    bool foundTarget = false;
    for (size_t i = 0; i < count; i++) {
        PrivacyDisplay d = displays[i];
        if (!d.id || !d.online)
            continue;
        bool isVirtual = privacyIsFrostlightVirtual(d, sessionVirtualID);
        if (d.mirrors) {
            const PrivacyDisplay *target = privacyFindDisplay(displays, count, d.mirrors);
            if (!target)
                return PrivacyTopologyMirrorsVirtual;
            bool targetVirtual = privacyIsFrostlightVirtual(*target, sessionVirtualID);
            if (isVirtual || targetVirtual)
                return PrivacyTopologyMirrorsVirtual;
            // Two physical displays mirroring each other share one NSScreen on the primary;
            // we still verify the mirror target is covered below.
            continue;
        }
        if (isVirtual) {
            if (d.active && !d.asleep && privacyRectValid(d.bounds)) {
                if (requiredTargetID && d.id == requiredTargetID) {
                    foundTarget = true;
                    plan->primaryVirtualID = d.id;
                    plan->primaryVirtualBounds = d.bounds;
                } else if (!plan->primaryVirtualID ||
                           (sessionVirtualID && d.id == sessionVirtualID) ||
                           (!requiredTargetID && d.serial == FROSTLIGHT_SERIAL_PERSISTENT)) {
                    plan->primaryVirtualID = d.id;
                    plan->primaryVirtualBounds = d.bounds;
                }
            }
            continue;
        }
        if (requiredTargetID && d.id == requiredTargetID)
            return PrivacyTopologyTargetIsPhysical;
        // Skip deeply asleep inactive physical displays that have no active framebuffer;
        // if they wake later, privacyValidateChange catches them as newly added.
        if (!d.active && d.asleep)
            continue;
        if (!privacyRectValid(d.bounds))
            return PrivacyTopologyInvalidPhysicalBounds;
        if (plan->count >= PRIVACY_MAX_DISPLAYS)
            return PrivacyTopologyCoverageIncomplete;
        plan->ids[plan->count] = d.id;
        plan->bounds[plan->count] = d.bounds;
        plan->count++;
    }

    // Ensure any physical-to-physical mirror's target is actually covered.
    for (size_t i = 0; i < count; i++) {
        PrivacyDisplay d = displays[i];
        if (!d.id || !d.online || !d.mirrors)
            continue;
        if (!privacyIsFrostlightVirtual(d, sessionVirtualID) &&
            !privacyPlanContains(plan, d.mirrors))
            return PrivacyTopologyCoverageIncomplete;
    }

    if (requiredTargetID && !foundTarget) {
        const PrivacyDisplay *req = privacyFindDisplay(displays, count, requiredTargetID);
        if (req && !privacyIsFrostlightVirtual(*req, sessionVirtualID))
            return PrivacyTopologyTargetIsPhysical;
        return PrivacyTopologyNoVirtualDisplay;
    }
    if (!plan->primaryVirtualID)
        return PrivacyTopologyNoVirtualDisplay;
    return PrivacyTopologyOk;
}

// Validate a display topology change while privacy mode is already active.
// Existing covered physical displays may resize/move (their curtains update immediately),
// but any newly appearing physical display, mirroring with a virtual display, or loss of
// the virtual display fails conservatively.
static inline PrivacyTopologyStatus privacyValidateChange(const PrivacyCurtainPlan *active,
                                                          const PrivacyDisplay *displays,
                                                          size_t count, uint32_t requiredTargetID,
                                                          uint32_t sessionVirtualID,
                                                          PrivacyCurtainPlan *nextPlan) {
    PrivacyTopologyStatus status =
        privacyPlanCurtains(displays, count, requiredTargetID, sessionVirtualID, nextPlan);
    if (status != PrivacyTopologyOk) {
        if (status == PrivacyTopologyNoVirtualDisplay)
            return PrivacyTopologyVirtualLost;
        return status;
    }
    if (sessionVirtualID) {
        const PrivacyDisplay *virt = privacyFindDisplay(displays, count, sessionVirtualID);
        if (!virt || !virt->active || virt->asleep || !privacyRectValid(virt->bounds))
            return PrivacyTopologyVirtualLost;
    }
    for (size_t i = 0; i < nextPlan->count; i++) {
        if (!privacyPlanContains(active, nextPlan->ids[i]))
            return PrivacyTopologyPhysicalAdded;
    }
    return PrivacyTopologyOk;
}

static inline bool privacyCurtainCoversDisplay(CGRect curtainFrame, CGRect displayFrame) {
    if (!privacyRectValid(curtainFrame) || !privacyRectValid(displayFrame))
        return false;
    CGRect expanded = CGRectInset(curtainFrame, -1.0, -1.0);
    return CGRectContainsRect(expanded, displayFrame);
}

// Verify a mirrored window lies on a Frostlight virtual display and does not overlap
// any physical display (where it would sit behind an opaque curtain).
static inline bool privacyRectOnVirtual(CGRect rect, const PrivacyDisplay *displays, size_t count,
                                        uint32_t sessionVirtualID) {
    if (!privacyRectValid(rect))
        return false;
    bool onVirtual = false;
    for (size_t i = 0; i < count; i++) {
        PrivacyDisplay d = displays[i];
        if (!d.id || !d.online || !d.active || !privacyRectValid(d.bounds))
            continue;
        if (privacyIsFrostlightVirtual(d, sessionVirtualID)) {
            if (!d.asleep && CGRectIntersectsRect(rect, d.bounds))
                onVirtual = true;
        } else if (CGRectIntersectsRect(rect, d.bounds)) {
            return false;
        }
    }
    return onVirtual;
}

typedef enum {
    PrivacyEventKey = 1,
    PrivacyEventButton = 2,
    PrivacyEventScroll = 3,
    PrivacyEventMove = 4,
    PrivacyEventTapDisabled = 5,
} PrivacyEventKind;

typedef enum {
    PrivacyInputIgnore = 0,
    PrivacyInputTriggerLock = 1,
} PrivacyInputDecision;

typedef struct {
    int64_t remoteTag;
    int32_t hostPid;
    double pointerAccum;
    double lastMoveTime;
} PrivacyInputTracker;

static inline PrivacyInputDecision privacyClassifyEvent(PrivacyInputTracker *tracker,
                                                        PrivacyEventKind kind, int64_t userData,
                                                        int32_t sourcePid, double dx, double dy,
                                                        double now) {
    if (kind == PrivacyEventTapDisabled)
        return PrivacyInputTriggerLock;
    bool isRemote = tracker->remoteTag != 0 && userData == tracker->remoteTag &&
                    (sourcePid == 0 || sourcePid == tracker->hostPid);
    if (isRemote)
        return PrivacyInputIgnore;
    if (kind == PrivacyEventKey || kind == PrivacyEventButton || kind == PrivacyEventScroll)
        return PrivacyInputTriggerLock;
    if (kind == PrivacyEventMove) {
        double dist = hypot(dx, dy);
        if (!isfinite(dist) || dist <= 0.0)
            return PrivacyInputIgnore;
        if (tracker->lastMoveTime > 0.0 && now - tracker->lastMoveTime > 1.5)
            tracker->pointerAccum = 0.0;
        tracker->lastMoveTime = now;
        tracker->pointerAccum += dist;
        if (tracker->pointerAccum >= PRIVACY_POINTER_THRESHOLD)
            return PrivacyInputTriggerLock;
    }
    return PrivacyInputIgnore;
}

typedef enum {
    PrivacyStateInactive = 0,
    PrivacyStateActive = 1,
    PrivacyStateEnding = 2,
    PrivacyStateStopped = 3,
} PrivacyState;

typedef enum {
    PrivacyEndNone = 0,
    PrivacyEndLocalInput,
    PrivacyEndDisconnect,
    PrivacyEndDisplayChange,
    PrivacyEndStreamError,
    PrivacyEndWindowClosed,
    PrivacyEndSignal,
    PrivacyEndSystemSleep,
    PrivacyEndAlreadyLocked,
} PrivacyEndReason;

// Distributed notifications are hints. Only a fresh session observation can
// confirm lock. Missing state at the recovery deadline stays distinguishable.
typedef enum { LockUnknown, LockUnlocked, LockConfirmed } LockObservation;
typedef enum { LockPending, LockVerified, LockFailed, LockUnverified } LockOutcome;

typedef struct {
    PrivacyState state;
    LockOutcome outcome;
    PrivacyEndReason reason;
    bool lockRequested;
    double endStartedAt;
} PrivacyLifecycle;

static inline bool privacyBegin(PrivacyLifecycle *lc) {
    if (lc->state != PrivacyStateInactive)
        return false;
    memset(lc, 0, sizeof(*lc));
    lc->state = PrivacyStateActive;
    return true;
}

static inline bool privacyRequestEnd(PrivacyLifecycle *lc, PrivacyEndReason reason, double now,
                                     LockObservation observed) {
    if (lc->state != PrivacyStateActive)
        return false;
    lc->state = PrivacyStateEnding;
    lc->reason = reason;
    lc->endStartedAt = now;
    lc->lockRequested = observed != LockConfirmed;
    return true;
}

static inline bool privacyCanFinishTeardown(PrivacyLifecycle *lc, LockObservation observed, double now) {
    if (lc->state != PrivacyStateEnding)
        return lc->state == PrivacyStateStopped;
    if (observed == LockConfirmed)
        lc->outcome = LockVerified;
    else if ((now - lc->endStartedAt) * 1000.0 >= PRIVACY_LOCK_TIMEOUT_MS)
        lc->outcome = observed == LockUnlocked ? LockFailed : LockUnverified;
    else
        return false;
    lc->state = PrivacyStateStopped;
    return true;
}

static inline bool privacyWorkerLost(double now, double lastPulse) {
    return now - lastPulse > 4;
}

static inline bool privacyHeartbeatExpired(double now, double started, double lastPing) {
    return lastPing > 0 ? now - lastPing > 8 : now - started > 20;
}

static inline const char *privacyEndMessage(PrivacyEndReason reason) {
    switch (reason) {
    case PrivacyEndLocalInput:
        return "Privacy session ended due to local input on the Mac. Mac lock requested.";
    case PrivacyEndDisplayChange:
        return "Privacy session ended due to a Mac display change. Mac lock requested.";
    case PrivacyEndSystemSleep:
        return "Privacy session ended because the Mac is going to sleep. Mac lock requested.";
    case PrivacyEndAlreadyLocked:
        return "Privacy session ended because the Mac was locked.";
    case PrivacyEndSignal:
        return "Privacy session terminated on the Mac. Mac lock requested.";
    case PrivacyEndDisconnect:
        return "Privacy session disconnected. Mac lock requested.";
    case PrivacyEndWindowClosed:
        return "Mirrored window closed. Mac lock requested.";
    case PrivacyEndStreamError:
        return "Privacy session failed. Mac lock requested.";
    default:
        return "Privacy session ended.";
    }
}
