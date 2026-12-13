//! The console's CPU boost (libnx appletSetCpuBoostMode, "FastLoad"): the
//! CPU at 1785 MHz instead of 1020, the GPU down to 76.8 MHz, as games do
//! while they load. For RWKV's heavy work (replaying the history, re-scoring
//! the queue after an answer), which is all CPU. Only an application may ask
//! (title mode); elsewhere the request fails and nothing changes.
//!
//! Held by a guard: the boost lasts while any guard lives.

use std::sync::Mutex;

/// While it lives, the CPU is boosted.
pub struct Boost(());

static HOLDERS: Mutex<usize> = Mutex::new(0);

/// Boost the CPU until the guard goes.
pub fn hold() -> Boost {
    let mut holders = HOLDERS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
    *holders += 1;
    if *holders == 1 {
        set(true);
    }
    Boost(())
}

/// Whether the CPU is boosted: heavy work someone waits on is running (an
/// update's download holds meanwhile, src/update.rs).
pub fn held() -> bool {
    *HOLDERS.lock().unwrap_or_else(std::sync::PoisonError::into_inner) > 0
}

impl Drop for Boost {
    fn drop(&mut self) {
        let mut holders = HOLDERS.lock().unwrap_or_else(std::sync::PoisonError::into_inner);
        *holders -= 1;
        if *holders == 0 {
            set(false);
        }
    }
}

#[cfg(target_os = "horizon")]
fn set(on: bool) {
    extern "C" {
        // libnx (applet.h): Result appletSetCpuBoostMode(ApmCpuBoostMode mode)
        fn appletSetCpuBoostMode(mode: u32) -> u32;
    }
    const NORMAL: u32 = 0; // ApmCpuBoostMode_Normal
    const FAST_LOAD: u32 = 1; // ApmCpuBoostMode_FastLoad
    let rc = unsafe { appletSetCpuBoostMode(if on { FAST_LOAD } else { NORMAL }) };
    // (each change: a boost left on slows the GPU, so the log shows when it ends)
    match rc {
        0 => tracing::info!(on, "CPU boost"),
        _ => tracing::info!(on, rc = format!("{rc:#x}"), "CPU boost not available"),
    }
}

#[cfg(not(target_os = "horizon"))]
fn set(_on: bool) {}
