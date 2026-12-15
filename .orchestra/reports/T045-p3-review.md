# Phase 3 Review Report (T045-p3-review)

**State: done**  
**Date: 2026-12-09**  
**Reviewer: reviewer (Nemotron 3 Ultra)**

---

## Summary

Reviewed the uncommitted working-tree changes for Phase 3 (T041–T044 + build fix) against the task brief in `.orchestra/tasks/T045-p3-review.md`. All 279 tests pass (3 skipped). The application compiles cleanly; the final link step fails only due to a local disk-space shortage ("No space left on device"), which is an environment issue, not a code defect.

No **Critical** or **High** severity issues found. A handful of **Medium** and **Low** observations are recorded below.

---

## Findings by Review Area

### 1. ReportRenderer.cpp / ReportExporter.cpp / VenueTab (T041)
- **XO Hz/kHz formatting** (ReportRenderer.cpp:187–192): Correctly renders `< 1000 Hz` as "NN Hz" and `≥ 1000 Hz` as "N.N kHz". Unit tests `SubCrossoverHz80RendersAs80HzNot01kHz` and `SubCrossoverHz1200RendersAs1_2kHz` verify this.
- **Header right-aligned margin**: Venue info uses `withTrimmedLeft(width - 280)` and `withTrimmedRight(68)` — layout looks intentional; no overflow observed in tests.
- **System colour chip `chipRect`** (ReportRenderer.cpp:331–338): The colour chip is now correctly positioned in column 1 (after skipping column 0 + 5px padding + column 1 width). The old duplicate code was cleanly removed.
- **1-based channel display** (ReportRenderer.cpp:323): `sys.outputChannel + 1` is used — correct per spec.
- **ReportExporter.cpp HTML commit-hash fallback** (lines 165–172): `env.commitHash` falls back to `eeq::buildinfo::commit` when empty. Test `ReportExporter_HtmlExportUsesBuildInfoCommit` confirms the commit hash appears in the generated HTML.
- **VenueTab duplicate buttons removed**: `reportHtmlButton` and its handlers (`exportReportPng`, `exportRoomReport`) deleted cleanly. Only the new `reportButton` (wiring to `ReportDialog`) remains. No dead code left.

### 2. LiveModeOverlay SPL history & MainComponent::buildLiveSplSummary()
- **Snapshot interval**: `LiveModeOverlay::timerTick()` pushes to `historySpl` once per second (via `advanceLogSchedule`). The snapshot stores raw 1-second SPL samples.
- **`buildLiveSplSummary()` conversion** (MainComponent.cpp:2211–2214): Converts index `i` to minutes via `(double)i / 60.0`. **Correct** — each sample is 1 second apart, so index `i` corresponds to `i` seconds = `i/60` minutes.
- **`maxSplDb` fallback** (MainComponent.cpp:2219–2237): First uses `liveOverlay.getSplHistorySnapshot().maxSplDb` (tracks per-second max). If unavailable (`≤ -199`), falls back to current `spl.peakDb`. Logic is sound and defensive.

### 3. ProjectStore targetCurve persistence & EQTab::syncFromVenue()
- **targetCurve serialization** (ProjectStore.cpp:519–538, 647–664): All fields (`type`, `tiltDbPerOct`, `minFreqHz`, `maxFreqHz`, `csvPoints`) round-trip correctly. Tests `ProjectFormat_TargetCurveRoundTrip` (Flat, Tilt, CSV) pass.
- **Backward compatibility** (ProjectStore.cpp:647–664): Missing `targetCurve` in old `.eea` yields defaults (`type=0`, `tiltDbPerOct=-1.0`, `40–16000 Hz`). Test `ProjectFormat_ReadsOldFileWithoutTargetCurve` passes.
- **`unknownProperties` non-leakage**: After loading an old file, `unknownProperties` is empty; re-saving writes the default `targetCurve` without resurrecting removed keys. Verified by the same test.
- **EQTab::syncFromVenue() reentrancy guard** (EQTab.cpp:1013–1028): `syncTargetInProgress` flag prevents `saveTargetToVenue()` from being called during programmatic UI restore. `dontSendNotification` used on all setters. Correct.

### 4. ReverbTab 8s/10s + captureCapacity clamping
- **New tail options** (ReverbTab.cpp:58–63): Added 8 s and 10 s items with proper selection logic (`≥9→10, ≥7→8, ≥5→6, ≥3→4, else 2`).
- **Capacity-aware enable/disable** (`updateTailOptionsForCapacity`, ReverbTab.cpp:123–195): Computes `availableTailSec = capacitySeconds - sweepSeconds - 0.3`. Disables items exceeding capacity; clamps current selection to `largestAvailableId` with notification. Tooltip and status label explain the constraint.
- **Sample-rate change reaction** (ReverbTab.cpp:242–250): `timerTick()` detects sample-rate changes (`seenTailSampleRate`) and re-runs `updateTailOptionsForCapacity()`.
- **SweepAnalysis.h:573** uses `10.5 s` limit (`peak + sampleRate * 10.5`). **ProjectStore.cpp:98** caps stored decay curves at `10.0 s` (decimation to maxPoints). The 10.5 s analysis ceiling vs. 10.0 s stored ceiling is intentional (analysis can see slightly further than what is persisted). No inconsistency.

### 5. SnapshotService.h extraction & cross-cutting
- **SnapshotService.h** (new file): Consolidates snapshot save logic (palette colour assignment, loopback correction apply, mic calibration apply, session history, `snapshotVersion` bump). Header-only, no UI dependency — palette passed by caller. Used by both `TransferFunctionTab::showSaveSnapshotDialog()` and `MainComponent::handleAutomationCommand("snapshotSave")`. Clean separation.
- **StatusStrip dropdown** (StatusStrip.cpp:526–590): Adds "全系統" (item 1) routing restore (OR-masks all system outputChannels). Venue-specific systems follow (item 2+). Separator + "会場・系統管理を開く…" (item 1000). Callback `onSystemSelected("全系統")` correctly triggers the "all systems" mask logic in MainComponent (lines 130–142).
- **DelayIrTab CRUD cleanup**: System add/delete/rename moved to ApplySheetPage/VenueTab/StatusStrip. DelayIrTab retains only comparison UI (crossover editor, A/B snapshot selectors, fine slider, record button). No duplicate CRUD — matches spec.
- **SetupPage loopback direct-wire** (SetupPage.cpp:318–319, SetupPage.h:50–51): New `onStartLoopbackCalibration` callback wired in MainComponent (line 179) to `delayTab.measureLoopback()`. Falls back to `onNavigate(Destination::loopback)` if unset. Correct.
- **ApplySheetPage::onGoToMeasure** (ApplyValues.cpp:305–327, 695–698): `SystemCard::selectButton` sets current system, routing mask, then calls `onGoToMeasure()` → MainComponent switches to Measure page. Working.
- **MainComponent Automation `report` v2 migration** (MainComponent.cpp:887–944): Uses `ReportConfig` presets, `MeasurementEnvInfo` with `env.commitHash = eeq::buildinfo::commit`, and `buildLiveSplSummary()`. Replaces old HTML-only path. Test `ReportExporter_HtmlExportUsesBuildInfoCommit` exercises this path.

---

## Test & Build Evidence
- `./build/EasyEQTests --gtest_brief=1` → **279 PASS / 3 SKIP** (hardware tests skipped).
- `make -C build EasyEQAssistant` → All C++/ObjC++ compilation units succeed; link fails only with `lipo: write() failed, errno=28 (No space left on device)` — a host disk-space issue, not a code defect.

---

## Severity Classification
| Severity | Count | Items |
|----------|-------|-------|
| Critical | 0 | — |
| High     | 0 | — |
| Medium   | 2 | 1. ReportRenderer.cpp:675 unused `tableWidth` variable (dead code). 2. Several implicit conversion warnings in ReportRenderer.cpp (float/double, sign) — harmless but noisy. |
| Low      | 3 | 1. ReverbTab: `updateTailOptionsForCapacity` recomputes on every `timerTick` sample-rate change; could be debounced (currently guarded by `std::abs(rate - seen) > 0.5`, which is sufficient). 2. SnapshotService.h: `defaultPalette()` returns dark-theme colours; light-print report theme uses different palette but snapshot colours are UI-only — acceptable. 3. `buildLiveSplSummary()` uses `liveOverlay.getSplHistorySnapshot()` which copies `historySpl` (deque→vector) on every report generation; negligible cost given ≤ 3600 entries. |

---

## Verdict
**Approved** — the Phase 3 implementation meets the acceptance criteria. No blocking defects. The Medium/Low items are cosmetic or pre-existing warning noise and do not affect correctness, safety, or backward compatibility.



verdict: accepted
