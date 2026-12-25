/* Patch 514/516: ODIN_STALL=<logfile> measurement, implemented in hangdump.cpp.
 * Without the variable every entry point returns after one test. */
#ifndef STALL516_H
#define STALL516_H

extern "C" unsigned long OdinStallBegin(void);
extern "C" void OdinStallEnd(int cat, unsigned long start, unsigned long obj,
                             unsigned long caller, unsigned long owner);
extern "C" void OdinHoldAcquired(int isCs, const volatile void *lock, unsigned long caller);
extern "C" void OdinHoldRelease(const volatile void *lock);
extern "C" unsigned long OdinHoldOwner(const volatile void *lock);

#define STALL_WAIT      14
#define STALL_VALLOC    15
#define STALL_VFREE     16
#define STALL_VPROTECT  17

/* times the enclosing function, whatever way it returns */
struct Stall516 {
    unsigned long t, obj;
    int cat;
    Stall516(int c, unsigned long o) : t(OdinStallBegin()), obj(o), cat(c) {}
    ~Stall516() { if(t) OdinStallEnd(cat, t, obj, 0, 0); }
};
#endif
