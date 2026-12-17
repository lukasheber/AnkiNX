# RWKV models

The FSRS-7 fork's RWKV model pairs, f32 weights, as bundled with
[JSchoreels/anki](https://github.com/JSchoreels/anki) build 118 (unchanged in builds 124 and 126)
(`qt/aqt/rwkv_inference/`), the files its desktop loads (`RWKV_SIZE_MODELS`
and `RWKV_MODEL_FILES` in `qt/aqt/rwkv_model.py`):

- Small (the default, as on the desktop): `sm118/` two-head model (RWKV-Curve:
  intervals, S90; with its answer-time head), `sm113/` Instant-Only model
  (RWKV-Instant: recall now).
- Tiny (Deck options > RWKV > Advanced): `sm130th/` six-layer two-head model,
  `sm130io/` six-layer Instant-Only model; RWKV-Instant blends the two, as the
  desktop does.

## Where the weights come from

The files are bundled unmodified from the fork's build 118. The models were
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
