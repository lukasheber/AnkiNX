//! Each deck option's help, the desktop's (the text its deck options show
//! for a setting's title), by `deck_options`' keys.

use anki::prelude::I18n;
use serde_json::json;
use serde_json::Value;

/// The help texts, without one for the options AnkiNX words its own way.
pub fn texts(tr: &I18n) -> Value {
    let s = |parts: &[std::borrow::Cow<str>]| {
        let parts: Vec<String> = parts.iter().map(|part| plain(part)).collect();
        parts.join("\n\n")
    };
    let mut all = json!({
        "new_per_day": s(&[
            tr.deck_config_new_limit_tooltip(),
            tr.deck_config_limit_deck_v3(),
            tr.deck_config_tab_description(),
        ]),
        "new_cards_ignore_review_limit": s(&[
            tr.deck_config_affects_entire_collection(),
            tr.deck_config_new_cards_ignore_review_limit_tooltip(),
        ]),
        "apply_all_parent_limits": s(&[
            tr.deck_config_affects_entire_collection(),
            tr.deck_config_apply_all_parent_limits_tooltip(),
        ]),
        "reviews_per_day": s(&[
            tr.deck_config_review_limit_tooltip(),
            tr.deck_config_limit_interday_bound_by_reviews(),
            tr.deck_config_limit_deck_v3(),
            tr.deck_config_tab_description(),
        ]),
        "learn_steps": s(&[tr.deck_config_learning_steps_tooltip()]),
        "graduating_interval_good": s(&[tr.deck_config_graduating_interval_tooltip()]),
        "graduating_interval_easy": s(&[tr.deck_config_easy_interval_tooltip()]),
        "relearn_steps": s(&[tr.deck_config_relearning_steps_tooltip()]),
        "minimum_lapse_interval": s(&[tr.deck_config_minimum_interval_tooltip()]),
        "leech_threshold": s(&[tr.deck_config_leech_threshold_tooltip()]),
        "leech_action": s(&[tr.deck_config_leech_action_tooltip()]),
        "bury_new": s(&[tr.deck_config_bury_new_tooltip(), tr.deck_config_bury_priority_tooltip()]),
        "bury_reviews": s(&[tr.deck_config_bury_review_tooltip(), tr.deck_config_bury_priority_tooltip()]),
        "bury_interday_learning": s(&[
            tr.deck_config_bury_interday_learning_tooltip(),
            tr.deck_config_bury_priority_tooltip(),
        ]),
        "skip_question_when_replaying_answer": s(&[tr.deck_config_always_include_question_audio_tooltip()]),
        "show_timer": s(&[tr.deck_config_show_answer_timer_tooltip()]),
        "stop_timer_on_answer": s(&[tr.deck_config_stop_timer_on_answer_tooltip()]),
        "cap_answer_time_to_secs": s(&[tr.deck_config_maximum_answer_secs_tooltip()]),
        "seconds_to_show_question": s(&[tr.deck_config_seconds_to_show_question_tooltip_3()]),
        "seconds_to_show_answer": s(&[tr.deck_config_seconds_to_show_answer_tooltip_2()]),
        "wait_for_audio": s(&[tr.deck_config_wait_for_audio_tooltip_2()]),
        "question_action": s(&[tr.deck_config_question_action_tool_tip()]),
        "answer_action": s(&[tr.deck_config_answer_action_tooltip_2()]),
        "maximum_review_interval": s(&[tr.deck_config_maximum_interval_tooltip()]),
        "custom_scheduling": s(&[tr.deck_config_custom_scheduling_tooltip()]),
    });
    let schedulers = json!({
        "fsrs": s(&[tr.deck_config_fsrs_tooltip()]),
        "desired_retention": s(&[
            tr.deck_config_desired_retention_tooltip(),
            tr.deck_config_desired_retention_tooltip2(),
        ]),
        "fsrs_params": s(&[tr.deck_config_weights_tooltip2()]),
        "optimize": s(&[tr.deck_config_compute_optimal_weights_tooltip2()]),
        "param_search": s(&[tr.deck_config_compute_optimal_weights_tooltip2()]),
        "reschedule": s(&[tr.deck_config_reschedule_cards_on_change_tooltip()]),
        "fsrs_health_check": s(&[
            tr.deck_config_affects_entire_collection(),
            tr.deck_config_health_check_tooltip1(),
            tr.deck_config_health_check_tooltip2(),
        ]),
        "starting_ease": s(&[tr.deck_config_starting_ease_tooltip()]),
        "easy_bonus": s(&[tr.deck_config_easy_bonus_tooltip()]),
        "interval_modifier": s(&[tr.deck_config_interval_modifier_tooltip()]),
        "hard_interval": s(&[tr.deck_config_hard_interval_tooltip()]),
        "new_interval": s(&[tr.deck_config_new_interval_tooltip()]),
    });
    // (which deck's display order counts: under each of its options, as there)
    let deck = tr.deck_config_display_order_will_use_current_deck();
    let order = |text: std::borrow::Cow<str>| s(&[text, deck.clone()]);
    let display_order = json!({
        "new_gather_order": order(tr.deck_config_new_gather_priority_tooltip_3()),
        "new_sort_order": order(tr.deck_config_new_card_sort_order_tooltip_2()),
        "new_mix": order(tr.deck_config_new_review_priority_tooltip()),
        "interday_learning_mix": order(tr.deck_config_interday_step_priority_tooltip()),
        "review_order": order(tr.deck_config_review_sort_order_tooltip()),
    });
    // The fork's own options.
    let fork = json!({
        "scheduler": s(&[tr.deck_config_rwkv_description(), tr.deck_config_fsrs_description()]),
        "same_day_reviews_ignore_limit": s(&[tr.deck_config_same_day_reviews_ignore_review_limit_tooltip()]),
        "include_suspended": s(&[tr.deck_config_include_suspended_cards_in_learnable_pool_tooltip()]),
        "suspended_order": s(&[tr.deck_config_suspended_card_order_tooltip()]),
        "new_gather_field": order(tr.deck_config_note_field_tooltip()),
        "intraday_learning_mix": order(tr.deck_config_intraday_step_priority_tooltip()),
        "load_balancer": s(&[tr.deck_config_load_balancer_enabled_tooltip()]),
        "review_fuzz_enabled": s(&[tr.deck_config_review_fuzz_enabled_tooltip()]),
        "fsrs_minimum_interval": s(&[tr.deck_config_fsrs_minimum_interval_tooltip()]),
    });
    let rwkv = json!({
        "rwkv_minimum_reviews_per_day": s(&[tr.deck_config_rwkv_review_minimum_reviews_per_day_tooltip()]),
        "rwkv_new_cards_ignore_minimum": s(&[tr.deck_config_rwkv_review_new_cards_ignore_minimum_reviews_tooltip()]),
        "rwkv_respect_subdeck_minimums": s(&[tr.deck_config_rwkv_review_respect_subdeck_minimums_tooltip()]),
        "rwkv_min_intervening_reviews": s(&[tr.deck_config_rwkv_review_min_intervening_reviews_tooltip()]),
        "rwkv_min_elapsed_secs": s(&[tr.deck_config_rwkv_review_min_elapsed_secs_tooltip()]),
        "rwkv_enforce_grade_order": s(&[tr.deck_config_rwkv_review_enforce_grade_order_tooltip()]),
        "rwkv_single_model": s(&[tr.deck_config_rwkv_single_model_explanation()]),
        "rwkv_precompute_next_card": s(&[tr.deck_config_rwkv_review_precompute_next_card_tooltip()]),
        "rwkv_candidate_refresh": s(&[tr.deck_config_rwkv_review_candidate_refresh_tooltip()]),
        "rwkv_refresh_interval": s(&[tr.deck_config_rwkv_review_refresh_interval_tooltip()]),
    });
    for more in [schedulers, display_order, fork, rwkv] {
        if let (Some(all), Value::Object(more)) = (all.as_object_mut(), more) {
            all.extend(more);
        }
    }
    all
}

/// The desktop's Markdown as plain text: its line breaks joined (they are the
/// translation files'), blank lines and list items kept, `code` and **bold**
/// without their marks, links by their words.
pub fn plain(text: &str) -> String {
    let mut out = String::new();
    let mut gap = true;
    for line in crate::api::without_bidi_isolates(text).lines() {
        let line = line.trim();
        if line.is_empty() {
            gap = true;
            continue;
        }
        let item = line.strip_prefix("- ").or_else(|| line.strip_prefix("* "));
        if !out.is_empty() {
            // (Chinese and Japanese are written without spaces)
            let spaced = !out.ends_with(is_cjk) || !line.starts_with(is_cjk);
            out.push_str(if gap {
                "\n\n"
            } else if item.is_some() {
                "\n"
            } else if spaced {
                " "
            } else {
                ""
            });
        }
        if let Some(item) = item {
            out.push_str("• ");
            out.push_str(item);
        } else {
            out.push_str(line);
        }
        gap = false;
    }
    unlinked(&out.replace("**", "").replace('`', ""))
}

fn is_cjk(c: char) -> bool {
    matches!(c, '\u{3000}'..='\u{30ff}' | '\u{3400}'..='\u{9fff}' | '\u{ff00}'..='\u{ffef}')
}

/// "[words](address)" as "words".
fn unlinked(text: &str) -> String {
    let mut out = String::new();
    let mut rest = text;
    while let Some(open) = rest.find('[') {
        let link = rest[open..].find("](").map(|i| open + i).and_then(|middle| {
            let end = middle + rest[middle..].find(')')?;
            (!rest[open + 1..middle].contains('[')).then_some((middle, end))
        });
        let Some((middle, end)) = link else {
            out.push_str(&rest[..=open]);
            rest = &rest[open + 1..];
            continue;
        };
        out.push_str(&rest[..open]);
        out.push_str(&rest[open + 1..middle]);
        rest = &rest[end + 1..];
    }
    out + rest
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn markdown_to_plain_text() {
        assert_eq!(plain("When you press\nthe `Again` button."), "When you press the Again button.");
        assert_eq!(plain("One.\n\n\nTwo **bold**."), "One.\n\nTwo bold.");
        assert_eq!(plain("Works:\n\n- One\n  more\n- Two"), "Works:\n\n• One more\n• Two");
        assert_eq!(plain("See [the manual](https://a.b/c) [1]."), "See the manual [1].");
        assert_eq!(plain("学习\n阶段"), "学习阶段");
    }

    #[test]
    fn every_text_is_there_and_clean() {
        for lang in ["en", "es", "pt-BR", "ja", "zh-CN"] {
            let texts = texts(&I18n::new(&[lang]));
            for (key, text) in texts.as_object().unwrap() {
                let text = text.as_str().unwrap();
                assert!(!text.is_empty(), "{lang} {key}");
                assert!(!text.contains(['`', '{', '\u{2068}']) && !text.contains("]("), "{lang} {key}: {text}");
            }
        }
    }
}
