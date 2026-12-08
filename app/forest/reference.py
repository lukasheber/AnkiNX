"""Check the Rust port of the forest (switch/anki_switch_core/src/forest.rs) against the add-on.

  forest_dump <collection.anki2> [nature] [--exclude deck] [--start date] [--keep] [--no-suspended] > dump.json
  python3 app/forest/reference.py <collection.anki2> dump.json [the same options]

Works the forest out with Memory Forest's own Python (app/library/memory-forest), for the same
day and clock as the dump, as its payload.py does with its default settings on Peaceful, and
lists every difference from the port's. Exits 1 if there is any.
"""

from __future__ import annotations

import datetime as dt
import json
import os
import sqlite3
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "library", "memory-forest"))

import events  # noqa: E402
import i18n  # noqa: E402
import journal  # noqa: E402
import forest_data  # noqa: E402
import milestones  # noqa: E402
import scene  # noqa: E402
import study_log  # noqa: E402
import types  # noqa: E402


def _recap_module():
    """recap.py, whose answers live in the add-on's state file (aqt): here none was ever given."""
    path = os.path.join(os.path.dirname(HERE), "library", "memory-forest", "recap.py")
    src = open(path, encoding="utf-8").read()
    src = src.replace("from . import milestones", "import milestones")
    src = src.replace("from .state import load_state, save_state", "load_state = lambda: {}\nsave_state = lambda s: None")
    mod = types.ModuleType("recap")
    exec(compile(src, path, "exec"), mod.__dict__)
    return mod


recap = _recap_module()

PAGE_LEAVES_OUT = ("mature", "day")


class DB:
    """The add-on's DBProxy, as its dev scripts stand it in (.all / .scalar)."""

    def __init__(self, path: str):
        self.con = sqlite3.connect(f"file:{path}?mode=ro", uri=True)

    def all(self, sql, *args):
        return self.con.execute(sql, args).fetchall()

    def scalar(self, sql, *args):
        row = self.con.execute(sql, args).fetchone()
        return row[0] if row else None


def deck_and_children(db: DB, chosen: list) -> set:
    """The decks chosen and all their subdecks (scope.excluded_decks; Anki's deck_and_child_ids)."""
    decks = db.all("select id, name from decks")
    out = set()
    for did in chosen:
        name = next((n for d, n in decks if d == did), None)
        if name is not None:
            out |= {d for d, n in decks if n == name or n.startswith(name + "\x1f")}
    return out


def expected(db: DB, cutoff: int, today: int, now: float, nature: str, excluded: set, start: str | None,
             keep: bool, suspended: bool, custom: dict | None = None, first_day: bool = False) -> dict:
    """events_state.apply and payload.payload on the add-on's first look (nothing remembered yet),
    with the review log all there, for these Decks tab settings and Customize changes (`custom`, the
    config's nature_custom; the rest at their defaults). `first_day`: a new install's first day."""
    # scope.since, trees_since, counts_since
    since = None
    if start:
        anki_today = study_log.day_date(0, cutoff)
        since = study_log.day_start(min(dt.date.fromisoformat(start), anki_today), cutoff)
    trees_since = None if keep else since
    counted = study_log.days_ago(since, cutoff) if keep and since is not None else None
    rows = study_log.load_rows(db, cutoff, excluded=excluded, since=trees_since, suspended=suspended)
    forest = forest_data.build_forest(rows, cutoff, today, now, counted)
    planted = forest["trees"]  # (payload.payload: the year's recap counts them)
    first_week = bool(forest["trees"]) and forest["trees"][0]["ago"] < 7  # (payload.NEW_TREE_GLOW_DAYS)
    rules = events.rules(nature, custom)
    days = forest["review_days"]
    # events_state._nature_days
    nature_days = days
    if excluded or since is not None:
        nature_days = study_log.load_review_days(db, cutoff, set(), None)
        if since is not None:
            first = study_log.days_ago(since, cutoff)
            nature_days = {d for d in nature_days if d <= first}
    date = lambda d: study_log.day_date(d, cutoff).isoformat()  # noqa: E731
    extras = {"nature": nature, "craters": [], "strike": None, "doom": None, "fire": None,
              "strikeAfter": rules["strike_after"]}
    if nature == "merciless":
        out = events.merciless(forest["trees"], nature_days, frozenset(), rules["strike_after"])
        if out["latest"]:
            latest = out["latest"]
            extras["craters"] = [dict(c, date=date(c["ago"])) for c in out["craters"]]
            # (on a first look nothing has been seen: a strike that is news is fresh, with the forest it took)
            news = latest["ago"] <= events.STRIKE_NEWS_DAYS
            extras["strike"] = {"date": date(latest["ago"]), "lost": latest["lost"], "seen": date(latest["ago"]),
                                "fresh": news, "news": news, "told": news}
            if news:
                took = forest_data.merge_old({"trees": latest["before"]})
                extras["strike"].update(before=took["trees"], merged=took.get("merged"))
        if out["hits"]:
            hit = out["hits"][-1]
            reviews = sum(n for d, n in forest["day_reviews"].items() if d < hit)
            forest = forest_data.rebuild(forest, out["trees"], {d for d in days if d < hit}, reviews)
        if out["doom"]:
            extras["doom"] = out["doom"]
    elif nature == "wild":
        trees, extras["fire"] = events.set_fire(forest["trees"], nature_days, forest_data.MAX_INDIVIDUAL_TREES,
                                                rules["fire_from"], rules["fire_heal"])
        forest = dict(forest, trees=trees)
    animal_stats = forest["stats"]  # (1.7's ten go by the forest's own stats: milestones.released)
    visitors = milestones.visitors(animal_stats, milestones.arrivals(animal_stats, {}, None), today)
    trees = events.mark_big_days(forest["trees"])
    stagnation = events.stagnation(trees, days, rules["grass_after"])
    if stagnation and not study_log.has_new_cards(db, excluded):
        stagnation = 0.0
    overdue, counts = study_log.load_backlog(db, today, cutoff, events.REVIEW_HELL_USUAL_DAYS, excluded)
    usual = events.usual_reviews(counts)
    backlog = {"overdue": overdue, "usual": round(usual), "hell": round(events.review_hell(overdue, usual), 3),
               "cleared": False}
    cured = study_log.load_cured(db, cutoff, events.CURED_DAYS, excluded)
    trees = [dict(t, cured=cured[t["ago"]]) if cured.get(t["ago"]) else t for t in trees]
    # events_state.keep_calm
    on = events.marks(rules)
    extras["marks"] = on
    if not on["crows"]:
        trees = events.calm_trees(trees)
    if not on["grass"]:
        stagnation = 0.0
    if not on["tumbleweeds"]:
        if backlog["cleared"]:
            extras["cleared_quietly"] = True
        backlog = dict(backlog, hell=0.0, cleared=False)
    anki_today = study_log.day_date(0, cutoff)
    ann_all = milestones.anniversaries(trees, anki_today)
    merged = forest_data.merge_old(dict(forest, trees=trees))
    merged_count = len(trees) - len(merged["trees"])
    # payload._page_stats: the streak from the forest's own days, unless they begin at the start date
    free_runs = study_log.load_free_days(db, cutoff, None, excluded)
    free = set()
    for older, newer in free_runs:
        # (runs are [older, newer] in days ago: older >= newer; payload._free_days)
        free |= set(range(newer, older + 1))
    kept = trees_since is None
    streak_days = set(rows.day_reviews) if kept else set(study_log.load_day_reviews(db, cutoff, None, excluded, None))
    streak, longest = forest_data._streaks(streak_days, frozenset(free))
    # the journal under a clear night's sky and under any other (payload.payload: the news, or the
    # forest's own line)
    evs = scene.events(forest["stats"], anki_today)
    # (a new install's first day on years of history: where all these trees came from)
    welcome = (i18n.t("journal.grown_from_your_reviews_since", date=i18n.day_month_year(dt.date.fromisoformat(trees[0]["date"])))
               if first_day and len(trees) > 1 else "")
    lines = {}
    for sky, mood in (("starry", {"time": "night", "weather": "clear"}), ("plain", {"time": "day", "weather": "clear"})):
        lines[sky] = news_line(extras, backlog) or journal.journal(
            dict(forest, trees=trees, visitors=visitors), mood, anki_today, ann_all, evs, stagnation) or welcome
    # the study heatmap's data (payload._calendar, the whole collection's)
    day_reviews, day_time, own = rows.day_reviews, rows.day_time, rows.day_reviews
    forest_start = counts_from = None
    if counted is not None:
        counts_from = study_log.day_date(counted, cutoff).isoformat()
    elif since is not None:
        forest_start = study_log.day_date((cutoff - 1 - since) // study_log.DAY_SECS, cutoff).isoformat()
        day_reviews = study_log.load_day_reviews(db, cutoff, None, excluded, None)
        day_time = study_log.load_day_time(db, cutoff, None, excluded)
    oldest = max(day_reviews, default=0)
    calendar = {
        "start": study_log.day_date(oldest, cutoff).isoformat(),
        "days": [day_reviews.get(a, 0) for a in range(oldest, -1, -1)],
        "time": [day_time.get(a, 0) for a in range(oldest, -1, -1)],
        "due": study_log.load_due(db, today, 800, excluded),
        "planted": [[t["ago"], t["n"]] for t in trees],
        "animals": milestones.animal_days(visitors, trees, own, today),
        "ponds": [[t["gap_from"], t["gap_to"]] for t in trees if t.get("gap") and t.get("gap_from") and t.get("gap_to")],
        "free": [r for r in free_runs if r[1] <= oldest],
        "forestStart": forest_start,
        "countsFrom": counts_from,
    }
    # the year's look back (payload._recap, recap.for_page), on Anki's day: nothing answered yet, no
    # days off; the animals' names and the heatmap's look are the page's (runner.js, the app)
    record = None
    if since is not None and counted is None:
        days_all = study_log.load_day_reviews(db, cutoff, None, excluded, None)
        record = (days_all, study_log.load_day_time(db, cutoff, None, excluded))
    date_of = lambda ago: study_log.day_date(ago, cutoff)  # noqa: E731

    def decks(year):
        # (every deck by its full name: the history has no filtered deck)
        names = {did: name.replace("\x1f", "::") for did, name in db.all("select id, name from decks")}
        rows_f = study_log.load_deck_firsts(db, excluded, study_log.day_start(dt.date(year, 1, 1), cutoff) * 1000)
        day = lambda ms: study_log.day_date((cutoff - 1 - ms // 1000) // study_log.DAY_SECS, cutoff)  # noqa: E731
        return recap.finished(rows_f, names, year, day, frozenset(excluded))
    look_back = recap.for_page(dict(forest, trees=trees, visitors=visitors), anki_today, anki_today, today, date_of,
                               free, set(), 1, lambda cal: cal, planted, record, decks)
    if look_back:
        for a in look_back["animals"]:
            a.pop("name", None)
            a.pop("came", None)
    return dict(extras, journalText=lines, calendar=calendar, recap=look_back, **{
        "trees": [{k: v for k, v in t.items() if k not in PAGE_LEAVES_OUT} for t in merged["trees"]],
        "stats": dict(forest["stats"], streak=streak, longest_streak=longest, streak_week=7),
        "visitors": visitors,
        # (in its first week, the day's new tree glows: payload.payload)
        "anniversaries": ([len(trees) - 1] if first_week and trees and trees[-1]["ago"] == 0
                          else [i - merged_count for i in ann_all if i >= merged_count]),
        "events": scene.events(forest["stats"], anki_today),
        "merged": merged.get("merged"),
        "forestSeed": forest["forest_seed"],
        "stagnation": stagnation,
        "backlog": backlog,
    })


def news_line(extras: dict, backlog: dict) -> str:
    """events_state.news_line (which imports aqt): an asteroid's strike, a fire, a backlog cleared."""
    strike, fire = extras.get("strike"), extras.get("fire")
    if strike and strike["news"] and strike.get("told"):
        return i18n.tn("events.an_asteroid_took_your_forest_of", strike["lost"], trees=strike["lost"])
    if fire:
        if fire.get("smoke"):
            missed = fire.get("from", events.FIRE_FROM) - 1
            if not missed:
                return i18n.t("events.smoke_is_rising_from_your_forest_study")
            return i18n.tn("events.smoke_is_rising_from_your_forest_n", missed)
        if fire["out"]:
            return i18n.t("events.the_last_of_the_fire_is")
        if fire["news"]:
            return i18n.tn("events.a_fire_broke_out_while_you", fire["trees"], trees=fire["trees"], days=fire.get("heal", events.FIRE_HEAL_DAYS))
    if backlog["cleared"]:  # (only with tumbleweeds to blow away: keep_calm)
        return i18n.t("events.you_cleared_your_overdue_reviews_the")
    if extras.get("cleared_quietly"):
        return i18n.t("events.you_cleared_your_overdue_reviews")
    return ""


def written(entry) -> str:
    """The port's journal line (id, n, values) as the add-on writes it."""
    if not entry:
        return ""
    values = {k: v for k, v in entry["values"].items() if k not in ("dates", "style")}
    long = entry["values"].get("style") == "long"  # (i18n.day_month_year, not journal._fmt_date's short one)
    for k in entry["values"].get("dates", []):
        values[k] = (i18n.day_month_year(dt.date.fromisoformat(values[k])) if long else journal._fmt_date(values[k]))
    return i18n.tn(entry["id"], entry["n"], **values) if entry["n"] is not None else i18n.t(entry["id"], **values)


def differences(want, got, path="") -> list:
    if isinstance(want, dict) and isinstance(got, dict):
        out = []
        for k in sorted(set(want) | set(got)):
            if k not in got:
                out.append(f"{path}.{k}: missing (add-on: {want[k]!r})")
            elif k not in want:
                out.append(f"{path}.{k}: extra ({got[k]!r})")
            else:
                out += differences(want[k], got[k], f"{path}.{k}")
        return out
    if isinstance(want, list) and isinstance(got, list):
        if len(want) != len(got):
            return [f"{path}: {len(got)} items, add-on {len(want)}"]
        return [d for i, (a, b) in enumerate(zip(want, got)) for d in differences(a, b, f"{path}[{i}]")]
    if isinstance(want, float) or isinstance(got, float):
        return [] if abs(float(want) - float(got)) < 1e-9 else [f"{path}: {got!r}, add-on {want!r}"]
    return [] if want == got else [f"{path}: {got!r}, add-on {want!r}"]


def main() -> None:
    db = DB(sys.argv[1])
    dump = json.load(open(sys.argv[2], encoding="utf-8"))
    at, page = dump["at"], dump["page"]
    # the same options as forest_dump's: a nature, --exclude (its deck ids are in the dump),
    # --start, --keep, --no-suspended, --custom (nature_custom, JSON), --first-day
    flags, nature, start, custom, i = sys.argv[3:], "peaceful", None, None, 0
    while i < len(flags):
        if flags[i] in ("--exclude", "--start", "--custom"):
            start = flags[i + 1] if flags[i] == "--start" else start
            custom = json.loads(flags[i + 1]) if flags[i] == "--custom" else custom
            i += 2
            continue
        if not flags[i].startswith("--"):
            nature = flags[i]
        i += 1
    excluded = deck_and_children(db, dump.get("excluded") or [])
    want = expected(db, at["cutoff"], at["today"], at["now"], nature, excluded, start, "--keep" in flags,
                    "--no-suspended" not in flags, custom, "--first-day" in flags)
    got = {k: page.get(k) for k in want}
    got["journalText"] = {sky: written(e) for sky, e in (page.get("journalLines") or {}).items()}
    got["calendar"] = {k: (page.get("calendar") or {}).get(k) for k in want["calendar"]}
    if want["recap"] and got["recap"]:
        r = want["recap"]
        print(f"recap {r['year']}: {r['studied']} days, {r['reviews']} reviews, {r['trees']} trees, label {r['label']}, "
              f"animals {[a['key'] for a in r['animals']]}, finished {[f['name'] for f in r['finished']]}, entry {r['entry']}")
    diffs = differences(want, got)
    print("journal:", want["journalText"])
    s = want["stats"]
    print(f"{s['trees']} trees ({len(want['trees'])} drawn), {s['cards']} cards, streak {s['streak']} "
          f"(longest {s['longest_streak']}), {s['ponds']} ponds, visitors {[v['key'] for v in want['visitors']]}, "
          f"{sum(1 for t in want['trees'] if t.get('big'))} big days, {sum(1 for t in want['trees'] if t.get('cured'))} with songbirds")
    print(f"{nature}: fire {want['fire']}, {len(want['craters'])} craters, strike {want['strike']}, doom {want['doom']}, "
          f"{sum(1 for t in want['trees'] if t.get('leeches'))} trees with crows, grass {want['stagnation']}, backlog {want['backlog']}")
    for d in diffs[:40]:
        print("  ", d)
    print("same as the add-on" if not diffs else f"{len(diffs)} differences")
    sys.exit(1 if diffs else 0)


if __name__ == "__main__":
    main()
