//! Optimizing a preset's FSRS parameters on the console (`optimize` in
//! api.rs), as Anki's deck options do: Anki's optimizer started as the
//! desktop starts it, then, when it found other parameters, the current and
//! the optimized ones evaluated on the review history, for the user to
//! choose. Runs on its own thread with the collection, the CPU boosted.

use std::sync::atomic::AtomicBool;
use std::sync::atomic::AtomicU8;
use std::sync::atomic::Ordering;

use anki::collection::Collection;
use anki::deckconfig::DeckConfig;
use anki::error::AnkiError;
use anki::error::Result;
use anki::prelude::DeckConfigId;
use anki::prelude::DeckId;
use anki::services::SchedulerService;
use anki_proto::deck_config::UpdateDeckConfigsMode;
use anki_proto::scheduler::ComputeFsrsParamsRequest;
use anki_proto::scheduler::ComputeFsrsParamsResponse;
use anki_proto::scheduler::EvaluateParamsLegacyRequest;

/// Stages of a run, for its progress.
pub const OPTIMIZING: u8 = 0;
/// Evaluating the current and optimized parameters.
pub const CHECKING: u8 = 1;

/// What a run needs, worked out from the preset when it starts.
pub struct Job {
    pub request: ComputeFsrsParamsRequest,
}

/// Anki's search syntax: `"` and `\` escaped (the desktop's escapeSearchText).
fn escape_search(text: &str) -> String {
    text.replace('\\', "\\\\").replace('"', "\\\"")
}

/// The preset's cards, suspended ones left out: what the optimizer uses when
/// the preset has no search of its own (the desktop's placeholder).
pub fn preset_search(name: &str) -> String {
    format!("preset:\"{}\" -is:suspended", escape_search(name))
}

/// Relearning steps that fit in a day, as the desktop's deck options count them.
fn relearning_steps_in_day(steps: &[f32]) -> u32 {
    let mut total = 0.0;
    let mut count = 0;
    for step in steps {
        total += step;
        if total >= 1440.0 {
            break;
        }
        count += 1;
    }
    count
}

/// "2024-05-01" -> its midnight in UTC, in ms (as the desktop's `new Date`).
fn date_ms(date: &str) -> i64 {
    chrono::NaiveDate::parse_from_str(date.trim(), "%Y-%m-%d")
        .ok()
        .and_then(|d| d.and_hms_opt(0, 0, 0))
        .map_or(0, |d| d.and_utc().timestamp_millis())
}

/// The run for `config` (the deck's preset), as the desktop's deck options
/// start it: the preset's search (its decks, suspended cards left out) or
/// its own, its current parameters, and the collection's health check
/// setting.
pub fn job(config: &DeckConfig, health_check: bool) -> Job {
    let c = &config.inner;
    let search = if c.param_search.trim().is_empty() {
        preset_search(&config.name)
    } else {
        c.param_search.clone()
    };
    Job {
        request: ComputeFsrsParamsRequest {
            search,
            current_params: config.fsrs_params().clone(),
            ignore_revlogs_before_ms: date_ms(&c.ignore_revlogs_before_date),
            num_of_relearning_steps: relearning_steps_in_day(&c.relearn_steps),
            health_check,
        },
    }
}

/// Log loss and RMSE (bins) of some parameters on the review history.
#[derive(Clone, Copy, Debug)]
pub struct Fit {
    pub log_loss: f32,
    pub rmse_bins: f32,
}

pub struct Outcome {
    pub response: ComputeFsrsParamsResponse,
    /// The optimizer found other parameters (to 4 decimals, as the desktop
    /// compares them); then both are evaluated.
    pub changed: bool,
    pub current: Option<Fit>,
    pub optimized: Option<Fit>,
}

fn same_params(current: &[f32], optimized: &[f32]) -> bool {
    optimized.is_empty()
        || (!current.is_empty()
            && current.len() == optimized.len()
            && current.iter().zip(optimized).all(|(a, b)| format!("{a:.4}") == format!("{b:.4}")))
}

/// Optimize, then evaluate when the parameters changed. Stops with
/// [AnkiError::Interrupted] once `cancelled` is set (the caller also sets
/// Anki's abort flag, which stops the optimizer itself).
pub fn run(col: &mut Collection, job: &Job, stage: &AtomicU8, cancelled: &AtomicBool) -> Result<Outcome> {
    // All CPU: the console's games boost it while they load, too.
    let _boost = crate::boost::hold();
    let check = || {
        if cancelled.load(Ordering::Relaxed) {
            Err(AnkiError::Interrupted)
        } else {
            Ok(())
        }
    };
    check()?;
    let response = SchedulerService::compute_fsrs_params(col, job.request.clone())?;
    check()?;
    let changed = !same_params(&job.request.current_params, &response.params);
    let mut outcome = Outcome { response, changed, current: None, optimized: None };
    if !changed {
        return Ok(outcome);
    }
    stage.store(CHECKING, Ordering::Relaxed);
    let evaluate = |col: &mut Collection, params: &[f32]| -> Result<Fit> {
        let fit = SchedulerService::evaluate_params_legacy(
            col,
            EvaluateParamsLegacyRequest {
                params: params.to_vec(),
                search: job.request.search.clone(),
                ignore_revlogs_before_ms: job.request.ignore_revlogs_before_ms,
            },
        )?;
        check()?;
        Ok(Fit { log_loss: fit.log_loss, rmse_bins: fit.rmse_bins })
    };
    // (empty current parameters: Anki evaluates its defaults)
    outcome.current = Some(evaluate(col, &job.request.current_params)?);
    outcome.optimized = Some(evaluate(col, &outcome.response.params)?);
    Ok(outcome)
}

fn invalid(message: &str) -> AnkiError {
    AnkiError::InvalidInput {
        source: anki::error::InvalidInputError { message: message.into(), source: None, backtrace: None },
    }
}

/// Save the optimized parameters to the preset `config_id` (still the
/// deck's), through Anki's own update, which updates the cards' memory
/// states (and, with `reschedule`, their due dates, as the desktop's
/// "Reschedule cards on change").
pub fn save(
    col: &mut Collection,
    deck_id: DeckId,
    config_id: DeckConfigId,
    outcome: &Outcome,
    reschedule: bool,
) -> Result<()> {
    let info = col.get_deck_configs_for_update(deck_id)?;
    let Some(mut config) = col.get_deck_config(config_id, false)? else {
        return Err(invalid("the preset no longer exists"));
    };
    // (as the desktop saves them: FSRS-6's, and Anki then drops older ones)
    config.inner.fsrs_params_6 = outcome.response.params.clone();
    // (the update gives the deck the preset saved: still the one it had)
    if info.current_deck.as_ref().map(|d| d.config_id) != Some(config_id.0) {
        return Err(invalid("the deck now has another preset"));
    }
    let mut request = crate::presets::update_request(&info, deck_id, vec![config], UpdateDeckConfigsMode::Normal);
    request.fsrs_reschedule = reschedule;
    col.update_deck_configs(request)?;
    Ok(())
}

/// Go back to the default parameters (the desktop's reset of its
/// parameters field): FSRS-6's and the older ones Anki falls back on.
pub fn clear_params(config: &mut DeckConfig) {
    config.inner.fsrs_params_6.clear();
    config.inner.fsrs_params_5.clear();
    config.inner.fsrs_params_4.clear();
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn job_as_the_desktop_starts_it() {
        let mut config = DeckConfig::default();
        config.name = r#"Say "hi" \o/"#.into();
        config.inner.relearn_steps = vec![10.0, 1000.0, 1440.0];
        config.inner.ignore_revlogs_before_date = "2024-05-01".into();
        let job = job(&config, true);
        assert_eq!(job.request.search, r#"preset:"Say \"hi\" \\o/" -is:suspended"#);
        assert_eq!(job.request.num_of_relearning_steps, 2);
        assert_eq!(job.request.ignore_revlogs_before_ms, 1_714_521_600_000);
        assert!(job.request.health_check);
        assert!(job.request.current_params.is_empty(), "the defaults");

        config.inner.param_search = "deck:French".into();
        config.inner.fsrs_params_5 = vec![0.5; 19];
        let job = super::job(&config, false);
        assert_eq!(job.request.search, "deck:French");
        assert_eq!(job.request.current_params.len(), 19, "older parameters, as Anki falls back on them");
        clear_params(&mut config);
        assert!(config.fsrs_params().is_empty());
    }

    #[test]
    fn parameters_compare_to_four_decimals() {
        assert!(same_params(&[0.12341, 2.0], &[0.12344, 2.0]));
        assert!(!same_params(&[0.1234, 2.0], &[0.1236, 2.0]));
        assert!(!same_params(&[], &[0.1; 21]), "defaults to parameters of its own");
        assert!(same_params(&[0.1; 21], &[]), "nothing optimized");
    }
}
