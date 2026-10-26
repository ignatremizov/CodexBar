# Linux dispatch priority fallback

Swift 6.3's Linux `libdispatch.so` calls `setpriority(PRIO_PROCESS, 0, nice)` when starting workers. User-initiated/interactive QoS requests negative nice values, which ordinary user services generally cannot obtain. The runtime logs every refusal, even though the work continues.

This target is linked only into the Linux **CodexBarCLI executable**, never the macOS app or the shared CodexBarCore library. The exported `setpriority` adapter recognizes calls originating in dynamically linked `libdispatch.so`; it does not install or modify any system library, use `LD_PRELOAD`, grant scheduling privileges, or filter logs.

For a dispatch worker's self-priority boost, the first actual kernel request determines whether elevation is permitted. An `EACCES` or `EPERM` response records a process-local fallback. That request and subsequent boosts are treated as advisory no-ops, leaving the worker's existing OS priority intact and allowing dispatch to retain its logical QoS. A mutex prevents simultaneous workers from repeatedly probing a denied boost. Non-boost requests, other callers, other processes/groups/users, and other errors retain native syscall behavior.

Every new CLI process rechecks its own permissions. There is no persisted machine/account decision to become stale. If the caller cannot be identified, including statically linked dispatch, the adapter passes through without changing behavior. It deliberately does not guess based on a thread name.

`make test` runs the isolated C cases and a standalone Swift concurrency/Dispatch smoke test. The latter uses `strace`, when installed, to prove that refused worker boosts stop after the first failure while asynchronous work still completes. No credentials, provider requests, or installed-app state are used.
