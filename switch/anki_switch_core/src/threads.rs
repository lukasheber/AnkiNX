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

#[cfg(target_os = "horizon")]
mod horizon {
    extern "C" {
        fn threadGetCurHandle() -> u32;
        fn svcGetCurrentProcessorNumber() -> u32;
        fn svcGetInfo(out: *mut u64, id0: u32, handle: u32, id1: u64) -> u32;
        fn svcGetThreadPriority(priority: *mut i32, handle: u32) -> u32;
        fn svcSetThreadCoreMask(handle: u32, preferred_core: i32, affinity_mask: u32) -> u32;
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
