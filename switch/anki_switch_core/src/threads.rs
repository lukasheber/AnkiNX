//! The worker threads of rayon's global pool, which RWKV (and FSRS's
//! optimizer) split their work over.
//!
//! On the console Rust's std can't tell how many cores there are
//! (`available_parallelism` has no case for Horizon), so rayon would start a
//! single worker. The pool gets one worker per core the process may use:
//! cores 0 to 2 for an application (Horizon keeps the fourth for the system,
//! unless the title's settings give it).
//!
//! libnx starts each thread at priority 0x3B, the one Horizon time-slices on
//! cores 0 to 2 (so the UI thread, at 0x2C, still runs first), with every core
//! of the process allowed but the default core preferred. Each worker keeps
//! that priority and those cores, and prefers a core of its own, so the
//! workers start spread out.
//!
//! Elsewhere (the host tests, the desktop preview) rayon's own default stays.

/// Starts rayon's global pool, before anything uses it. Once per process.
pub fn start() {
    static STARTED: std::sync::Once = std::sync::Once::new();
    STARTED.call_once(|| {
        let std_count = std::thread::available_parallelism()
            .map(|n| n.get().to_string())
            .unwrap_or_else(|e| format!("unknown ({e})"));
        #[cfg(target_os = "horizon")]
        let (built, cores) = {
            let mask = horizon::core_mask();
            let cores = horizon::cores(mask);
            let built = rayon::ThreadPoolBuilder::new()
                .num_threads(cores.len().max(1))
                .thread_name(|index| format!("rayon-{index}"))
                .start_handler(move |index| horizon::prefer(index, mask))
                .spawn_handler(horizon::spawn)
                .build_global();
            (built, format!("{mask:#x}"))
        };
        #[cfg(not(target_os = "horizon"))]
        let (built, cores): (Result<(), String>, String) = (Ok(()), "host".into());
        match built {
            Ok(()) => tracing::info!(
                threads = rayon::current_num_threads(),
                core_mask = %cores,
                std_count = %std_count,
                "rayon pool started"
            ),
            Err(e) => tracing::warn!(error = %e, core_mask = %cores, std_count = %std_count, "rayon pool not started"),
        }
    });
}

/// Ends the pool's workers, when the app exits (after the collection is
/// closed): the pool can't start again. On the console a thread left running
/// keeps its stack mapped after the app has gone, and the homebrew loader
/// can't take back the heap above it: the next app opened from the menu got
/// that much less memory (~150 MB per AnkiNX run, as the workers start once
/// the window and the backend have taken ~140 MB). Elsewhere nothing to do.
pub fn stop() {
    #[cfg(target_os = "horizon")]
    horizon::stop();
}

/// The calling thread to the back, for work nobody waits on (an update's
/// download): the lowest priority the process may give a thread, with the
/// process's last core preferred (the UI's is the first). Under the homebrew
/// loader that lowest is 0x3B, libnx's own default (0x3F is refused): the
/// same as RWKV's workers and syncing, below the UI (0x2C). Elsewhere nothing
/// changes.
pub fn background() {
    #[cfg(target_os = "horizon")]
    horizon::background();
}

#[cfg(target_os = "horizon")]
mod horizon {
    extern "C" {
        fn threadGetCurHandle() -> u32;
        fn svcGetCurrentProcessorNumber() -> u32;
        fn svcGetInfo(out: *mut u64, id0: u32, handle: u32, id1: u64) -> u32;
        fn svcGetThreadPriority(priority: *mut i32, handle: u32) -> u32;
        fn svcSetThreadCoreMask(handle: u32, preferred_core: i32, affinity_mask: u32) -> u32;
        fn svcSetThreadPriority(handle: u32, priority: u32) -> u32;
    }

    use std::sync::atomic::{AtomicU64, Ordering};
    use std::sync::Mutex;
    use std::time::{Duration, Instant};

    /// The workers' threads (by worker index), to join when they end:
    /// joining is what unmaps a thread's stack and frees it (libnx
    /// threadClose).
    static WORKERS: Mutex<Vec<(usize, libc::pthread_t)>> = Mutex::new(Vec::new());
    /// The workers that took the job ending them, one bit per index.
    static ENDED: AtomicU64 = AtomicU64::new(0);
    /// A worker's stack: rayon's default (libnx's own is 128 KiB).
    const STACK: usize = 2 << 20;
    /// How long the exit waits for a worker busy with a job. They are asked to
    /// end first, so this is only reached when something is stuck: a worker
    /// left running crashes once the app's code is gone.
    const STOP_WAIT: Duration = Duration::from_secs(10);

    /// A worker on a thread of our own (not std's, whose JoinHandle can't
    /// take a thread that ended in pthread_exit).
    pub(super) fn spawn(thread: rayon::ThreadBuilder) -> std::io::Result<()> {
        extern "C" fn run(arg: *mut libc::c_void) -> *mut libc::c_void {
            let thread = unsafe { Box::from_raw(arg.cast::<rayon::ThreadBuilder>()) };
            thread.run();
            std::ptr::null_mut()
        }
        let index = thread.index();
        let arg = Box::into_raw(Box::new(thread));
        unsafe {
            let mut attr: libc::pthread_attr_t = std::mem::zeroed();
            libc::pthread_attr_init(&mut attr);
            libc::pthread_attr_setstacksize(&mut attr, STACK);
            let mut id: libc::pthread_t = std::mem::zeroed();
            let rc = libc::pthread_create(&mut id, &attr, run, arg.cast());
            libc::pthread_attr_destroy(&mut attr);
            if rc != 0 {
                drop(Box::from_raw(arg));
                return Err(std::io::Error::from_raw_os_error(rc));
            }
            WORKERS.lock().unwrap_or_else(std::sync::PoisonError::into_inner).push((index, id));
        }
        Ok(())
    }

    /// Each worker ends its own thread (a job ending in pthread_exit, which
    /// skips the rest of rayon's loop: the pool is never used again), then
    /// the ended ones are joined. One still busy after STOP_WAIT
    /// is left running.
    pub(super) fn stop() {
        let workers = std::mem::take(&mut *WORKERS.lock().unwrap_or_else(std::sync::PoisonError::into_inner));
        if workers.is_empty() {
            return;
        }
        rayon::spawn_broadcast(|context| {
            ENDED.fetch_or(1 << context.index(), Ordering::SeqCst);
            unsafe { libc::pthread_exit(std::ptr::null_mut()) }
        });
        let all = workers.iter().fold(0u64, |mask, (index, _)| mask | 1 << index);
        let started = Instant::now();
        while ENDED.load(Ordering::SeqCst) & all != all && started.elapsed() < STOP_WAIT {
            std::thread::sleep(Duration::from_millis(5));
        }
        let ended = ENDED.load(Ordering::SeqCst);
        let mut joined = 0;
        for (index, id) in workers.iter() {
            if ended & 1 << index != 0 {
                unsafe { libc::pthread_join(*id, std::ptr::null_mut()) };
                joined += 1;
            }
        }
        tracing::info!(
            joined,
            left = workers.len() - joined,
            ms = started.elapsed().as_millis() as u64,
            "rayon pool stopped"
        );
    }

    const INFO_CORE_MASK: u32 = 0;
    const CUR_PROCESS_HANDLE: u32 = 0xFFFF_8001;
    /// The cores of an application, if Horizon doesn't say.
    const APPLICATION_CORES: u64 = 0b0111;

    /// The cores this process may run on.
    pub(super) fn core_mask() -> u64 {
        let mut mask = 0;
        let rc = unsafe { svcGetInfo(&mut mask, INFO_CORE_MASK, CUR_PROCESS_HANDLE, 0) };
        if rc != 0 || mask == 0 {
            APPLICATION_CORES
        } else {
            mask
        }
    }

    pub(super) fn cores(mask: u64) -> Vec<i32> {
        (0..64).filter(|core| mask & (1 << core) != 0).collect()
    }

    const INFO_PRIORITY_MASK: u32 = 1;

    /// The lowest priority (highest number) the process may give a thread.
    fn lowest_priority() -> Option<u32> {
        let mut mask = 0u64;
        let rc = unsafe { svcGetInfo(&mut mask, INFO_PRIORITY_MASK, CUR_PROCESS_HANDLE, 0) };
        (rc == 0 && mask != 0).then(|| 63 - mask.leading_zeros())
    }

    pub(super) fn background() {
        let mask = core_mask();
        let core = cores(mask).last().copied().unwrap_or(0);
        unsafe {
            let handle = threadGetCurHandle();
            let mut priority = 0;
            svcGetThreadPriority(&mut priority, handle);
            let lowest = lowest_priority();
            let set_priority = match lowest {
                Some(lowest) if lowest > priority as u32 => svcSetThreadPriority(handle, lowest),
                _ => 0,
            };
            let set_core = svcSetThreadCoreMask(handle, core, mask as u32);
            svcGetThreadPriority(&mut priority, handle);
            tracing::info!(
                priority = format!("{priority:#x}"),
                lowest = ?lowest.map(|p| format!("{p:#x}")),
                preferred = core,
                set_priority = format!("{set_priority:#x}"),
                set_core = format!("{set_core:#x}"),
                "background thread"
            );
        }
    }

    /// A worker's start: the `index`th core of the process preferred, any
    /// of them allowed.
    pub(super) fn prefer(index: usize, mask: u64) {
        let cores = cores(mask);
        let core = cores.get(index % cores.len().max(1)).copied().unwrap_or(0);
        unsafe {
            let handle = threadGetCurHandle();
            let started_on = svcGetCurrentProcessorNumber();
            let mut priority = 0;
            svcGetThreadPriority(&mut priority, handle);
            let set_core = svcSetThreadCoreMask(handle, core, mask as u32);
            // (a thread moves at its next reschedule)
            std::thread::yield_now();
            let runs_on = svcGetCurrentProcessorNumber();
            tracing::info!(
                worker = index,
                preferred = core,
                started_on,
                runs_on,
                priority = format!("{priority:#x}"),
                set_core = format!("{set_core:#x}"),
                "rayon worker"
            );
        }
    }
}
