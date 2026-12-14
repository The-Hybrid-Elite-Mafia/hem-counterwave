# Phase W: blind listening laboratory

Version 0.15.0 (shipped together with phase V). Spec Section 16 (listening validation), Section 38 (no fabricated results).

## What was built

| Part | Where | What it does |
|---|---|---|
| Test engine | `core/listening/ListeningTest.*` | ABX, blinded preference and MUSHRA-style sessions. Hidden assignments drawn from a seeded `mt19937_64`, trials shuffled, answers final (no edits), time per answer and free-text artifact notes kept. |
| Statistics | same | ABX: one-sided binomial p (exact). Preference: two-sided sign test over trials with a preference, "no difference" counted separately. MUSHRA: mean and 95% confidence interval per stimulus (Student t), ITU-R BS.1534-3 post-screening (listener excluded if the hidden reference is rated below 90 in more than 15% of trials). |
| Level matching | `levelMatchGainsDb` | BS.1770 integrated loudness over the joined excerpts; every stimulus is played at the loudness of the first. Gains are stored with the results. |
| Anchor | `makeAnchor` | the original low-passed at 3.5 kHz (BS.1534 low anchor), so a listener who cannot hear it is caught. |
| Excerpts | `autoExcerpts` or the user's loop | three 10-second passages spread across the song, or the shift-drag loop. Every stimulus plays from the same song position (sample-aligned). |
| Playback | `apps/studio/PlaybackEngine` | 6 blind listening sources (`Listen0..5`) mapped to session slots with a per-source gain; slot and gain are read once per audio block, so a switch never tears mid-block. The source label shows only "BLIND STIMULUS". |
| Studio model | `apps/studio/ListeningLabModel.*` | builds the session from the open song (original, restored, Gentle, Deep, anchor), level-matches, configures playback, plays a button (A/B/X, 1/2, REF/sliders) looped over the current excerpt, records answers, exports results. |
| Studio screen | LISTENING LAB tab of the restoration workspace | setup (test type, versions, excerpts, trials, listener name), trial screen (play buttons, answer buttons or MUSHRA sliders, note box, abort), result screen (plain-English findings, SAVE RESULTS, NEW TEST). Keyboard source shortcuts (1/2/3) are switched off while a test runs so the listener cannot un-blind it by accident. |
| Export | `exportResults` | `<song>_LISTENING_<KIND>_<id>.json` (full mapping revealed, gains, every answer), `.csv` (one row per trial), `.txt` (plain-English report). |
| Automation | `--listen abx|preference|mushra` | starts a test from the command line (screenshots / smoke tests). |

## Honest limits

* **No independent human listening test has taken place.** The numbers this lab produces come only from whoever sits
  at the computer. Nothing in CounterWave claims a listening result that a person did not produce in this screen.
* Real Suno songs have no clean original. The reference in these tests is the user's own file, so a result means
  "audible / preferred", never "closer to the original recording".
* One listener at a time; pooling several listeners' files is a spreadsheet job for now.
* MUSHRA needs at least three versions (reference, anchor, one candidate): run RESTORE or a Quick Clean render first.
* Hardware latency and the listener's playback chain are not measured.

## Verification

* `counterwave_tests listening`: 4 cases (session blinding and shuffling, final answers, ABX binomial values against
  exact fractions such as P(X>=6 of 12) = 2510/4096, sign test, MUSHRA mean / CI / post-screening, level matching on
  a -6 dB copy, the anchor losing its top end, automatic excerpts).
* `studio_tests listening_lab`: 1 case, 27 checks: full ABX run through the studio model on a real playback engine
  (null audio), sources and gains configured, buttons select the hidden stimulus, answers advance, results exported to JSON / CSV / TXT.
* GUI smoke screenshots: `reports/phase_W/listening_lab_setup.png`, `reports/phase_W/listening_lab_abx_trial.png`.

## [MODIFIED FILES] / [WHAT CHANGED & WHY]

* `apps/studio/PlaybackEngine.*`: added 6 listening sources, the Anchor slot and `setListenSource`; existing sources unchanged.
* `apps/studio/StudioSession.cpp`: handles the Anchor slot; loading a new song unpublishes it.
* `apps/studio/RestorationView.*`: the LISTENING LAB tab (was a "not built yet" note) now drives `ListeningLabModel`.
* `apps/studio/StudioApp.cpp`: owns the listening model, updates it each frame, `--listen` flag.
* `CMakeLists.txt`: new sources and tests.
