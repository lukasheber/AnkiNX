# RWKV models

The FSRS-7 fork's RWKV model pairs, f32 weights, as bundled with
[JSchoreels/anki](https://github.com/JSchoreels/anki) after build 124
(`qt/aqt/rwkv_inference/`), the files its desktop loads (`RWKV_SIZE_MODELS`
and `RWKV_MODEL_FILES` in `qt/aqt/rwkv_model.py`). These models read six
session inputs (time since the last answer, reviews in the last 10 and 60
minutes, the session's length, position and recent Again share) from show
times.

- Small (the default, as on the desktop): `sm195th/` two-head model
  (RWKV-Curve: intervals, S90; with its answer-time head), `sm205sio/`
  Instant-Only model (RWKV-Instant: recall now).
- Tiny (Deck options > RWKV > Advanced): `sm217tth/` six-layer two-head
  model, `sm217tio/` six-layer Instant-Only model; RWKV-Instant blends the
  two, as the desktop does.

## Where the weights come from

The files are bundled unmodified from the fork (after build 124). The models were
trained by the anki-rwkv project on the
[anki-revlogs-10k](https://huggingface.co/datasets/open-spaced-repetition/anki-revlogs-10k)
dataset, with targets from the srs-benchmark RWKV model. AnkiNX did not train
them, and they are not covered by AnkiNX's AGPL licence.

`WEIGHTS-NOTICE.md` is the upstream notice, kept as published. It states
upstream's position: no license is granted for the weights, and they should be
treated as subject to the dataset's terms. AnkiNX ships the files on the view
that trained parameters are statistical output with no human authorship, and so
are not subject to copyright.

Loaded by the backend (`switch/anki_switch_core/src/rwkv.rs`) from romfs.
