#ifndef ODIN_IOCP444_H
#define ODIN_IOCP444_H
struct Iocp444Stats {
    ULONG serial, handle, users, depth, peakDepth, headSeq;
    ULONG posts, files, dequeues, failedIO, signalFail, timeouts, timeoutQueued;
    ULONG emptyWake, waitErrors, ageSum, ageMax, ageLast;
    ULONG age0to1, age2to15, age16to63, age64to249, age250plus;
    ULONG publishMax, waitSuccessMax, waitTimeoutMax, consumerTid, producerTid;
};
extern "C" ULONG OdinIocp444Configure(ULONG enabled);
extern "C" ULONG OdinIocp444Snapshot(Iocp444Stats *out, ULONG capacity, ULONG *more);
#endif
