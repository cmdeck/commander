#include "cmdeck/commander/commander_workbench.hpp"

#include "guikit/core.hpp"
#include "keel/keel.h"

#if defined(TEST_CMDECK_COMMANDER_HAS_SW)
#include "guikit/sw.hpp"
#endif

namespace {

static keel::i32 g_failures = 0;

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            keel::eprintln("[FAIL] {} ({}:{})", #cond, __FILE__, __LINE__);          \
            ++g_failures;                                                            \
        }                                                                            \
    } while (0)

void TestNativeCommanderAsyncJobsAndInspector() {
    auto tmpDirRes = keel::fs_temp_dir();
    if (!tmpDirRes) {
        ++g_failures;
        return;
    }
    const keel::String base = keel::format("{}/cmdeck_commander_test", tmpDirRes.value().as_ref());
    const keel::String leftDir = keel::format("{}/left", base.as_ref());
    const keel::String rightDir = keel::format("{}/right", base.as_ref());
    keel::discard(keel::fs_remove_all(base.as_ref()));
    CHECK(keel::fs_create_dirs(leftDir.as_ref()).is_ok());
    CHECK(keel::fs_create_dirs(rightDir.as_ref()).is_ok());

    const keel::String csvPath = keel::format("{}/data.csv", leftDir.as_ref());
    const keel::String scriptPath = keel::format("{}/run.m", leftDir.as_ref());
    const keel::StringRef csvBody = "ColA,ColB\n10,20\n30,40\n";
    const keel::StringRef scriptBody = "x = 1:10;\ndisp(sum(x));\n";
    CHECK(keel::fs_write_text(csvPath.as_ref(), csvBody).is_ok());
    CHECK(keel::fs_write_text(scriptPath.as_ref(), scriptBody).is_ok());

    cmdeck::commander::CommanderWorkbenchConfig cfg{};
    cfg.asyncFileJobs = true;
    cfg.asyncInspectorWorker = false;
    cmdeck::commander::CommanderWorkbench wb(nullptr, cfg);

    wb.SetPanePath(0u, leftDir.as_ref());
    wb.SetPanePath(1u, rightDir.as_ref());

    keel::Array<cmdeck::commander::CommanderVolume> vols{};
    wb.Vfs().ListVolumes(vols);
    CHECK(!vols.empty());

    // 1. Async Copy with conflict resolution
    const keel::String dstCsv = keel::format("{}/data.csv", rightDir.as_ref());
    CHECK(wb.OpsModals().JobRunner().StartCopy(wb.Vfs(), csvPath.as_ref(), false, dstCsv.as_ref()));
    for (keel::u32 spin = 0u; spin < 200u; ++spin) {
        if (wb.OpsModals().JobRunner().Snapshot().IsFinished()) {
            break;
        }
        keel::sleep_ms(5u);
    }
    CHECK(wb.OpsModals().JobRunner().Snapshot().state == cmdeck::commander::CommanderJobState::Succeeded);
    wb.OpsModals().JobRunner().DismissFinished();
    CHECK(keel::fs_is_file(dstCsv.as_ref()));

    // Copy again onto existing dstCsv -> verify PausedConflict -> resolve with Skip!
    CHECK(wb.OpsModals().JobRunner().StartCopy(wb.Vfs(), scriptPath.as_ref(), false, dstCsv.as_ref()));
    bool sawConflict = false;
    for (keel::u32 spin = 0u; spin < 200u; ++spin) {
        const auto snap = wb.OpsModals().JobRunner().Snapshot();
        if (snap.state == cmdeck::commander::CommanderJobState::PausedConflict) {
            sawConflict = true;
            wb.OpsModals().JobRunner().ResolveConflict(cmdeck::commander::CommanderConflictChoice::Skip);
        }
        if (snap.IsFinished()) {
            break;
        }
        keel::sleep_ms(5u);
    }
    CHECK(sawConflict);
    wb.OpsModals().JobRunner().DismissFinished();
    // Verify dstCsv was preserved (not overwritten by scriptPath)
    auto preserved = keel::fs_read_text(dstCsv.as_ref());
    CHECK(preserved && preserved.value().as_ref() == csvBody);

    // 2. Headless UI render of dual panes, QuickView, InspectorModal, and FileEditorModal
    guikit::Context ui{};
    guikit::NullCanvas nc{};
#if defined(TEST_CMDECK_COMMANDER_HAS_SW)
    auto sw = guikit::sw::CreateSwCanvas(false);
    guikit::ICanvas& canvas = sw ? *sw : static_cast<guikit::ICanvas&>(nc);
#else
    guikit::ICanvas& canvas = nc;
#endif
    ui.BindCanvas(&canvas);

    wb.SetQuickView(true);
    ui.BeginFrame(guikit::Vec2{1280.0f, 760.0f}, 1.0f);
    wb.Render(ui);
    ui.EndFrame(canvas);

    wb.OpenInspector(csvPath.as_ref());
    CHECK(wb.ActiveMode() == cmdeck::commander::CommanderMode::Inspector);
    ui.BeginFrame(guikit::Vec2{1280.0f, 760.0f}, 1.0f);
    wb.Render(ui);
    ui.EndFrame(canvas);
    wb.CloseAllModals();

    CHECK(wb.OpenEditor(scriptPath.as_ref()));
    CHECK(wb.ActiveMode() == cmdeck::commander::CommanderMode::Editor);
    ui.BeginFrame(guikit::Vec2{1280.0f, 760.0f}, 1.0f);
    wb.Render(ui);
    ui.EndFrame(canvas);
    wb.CloseAllModals();

    // 3. Multi-select (`SelectByMask` / `InvertSelection`) + Batch Copy & Batch Delete
    {
        const keel::String extraTxt = keel::format("{}/notes.txt", leftDir.as_ref());
        CHECK(keel::fs_write_text(extraTxt.as_ref(), "multi-select batch test\n").is_ok());
        wb.ReloadPane(0u);

        CHECK(wb.SelectByMask(0u, "*.csv;*.m", true) == 2u);
        CHECK(wb.MarkedCount(0u) == 2u);
        CHECK(wb.IsEntryMarked(0u, "data.csv"));
        CHECK(wb.IsEntryMarked(0u, "run.m"));
        CHECK(!wb.IsEntryMarked(0u, "notes.txt"));

        wb.InvertSelection(0u);
        CHECK(wb.MarkedCount(0u) == 1u);
        CHECK(wb.IsEntryMarked(0u, "notes.txt"));

        wb.SelectByMask(0u, "*.m", true);
        CHECK(wb.MarkedCount(0u) == 2u); // notes.txt + run.m

        keel::Array<cmdeck::commander::CommanderBatchItem> batch{};
        wb.CollectEffectiveBatchItems(0u, batch);
        CHECK(batch.size() == 2u);

        CHECK(wb.OpsModals().JobRunner().StartBatchCopy(wb.Vfs(), batch.as_ref(), rightDir.as_ref()));
        for (keel::u32 spin = 0u; spin < 200u; ++spin) {
            if (wb.OpsModals().JobRunner().Snapshot().IsFinished()) break;
            keel::sleep_ms(5u);
        }
        CHECK(wb.OpsModals().JobRunner().Snapshot().state == cmdeck::commander::CommanderJobState::Succeeded);
        wb.OpsModals().JobRunner().DismissFinished();
        CHECK(keel::fs_is_file(keel::format("{}/notes.txt", rightDir.as_ref()).as_ref()));
        CHECK(keel::fs_is_file(keel::format("{}/run.m", rightDir.as_ref()).as_ref()));

        // Render pane with active multi-selection tint & status bar summary
        ui.BeginFrame(guikit::Vec2{1280.0f, 760.0f}, 1.0f);
        wb.Render(ui);
        ui.EndFrame(canvas);

        // Batch delete all 3 copied files in `rightDir`
        wb.ReloadPane(1u);
        CHECK(wb.SelectByMask(1u, "*.*", true) == 3u);
        keel::Array<cmdeck::commander::CommanderBatchItem> delBatch{};
        wb.CollectEffectiveBatchItems(1u, delBatch);
        CHECK(delBatch.size() == 3u);
        CHECK(wb.OpsModals().JobRunner().StartBatchDelete(wb.Vfs(), delBatch.as_ref()));
        for (keel::u32 spin = 0u; spin < 200u; ++spin) {
            if (wb.OpsModals().JobRunner().Snapshot().IsFinished()) break;
            keel::sleep_ms(5u);
        }
        CHECK(wb.OpsModals().JobRunner().Snapshot().state == cmdeck::commander::CommanderJobState::Succeeded);
        wb.OpsModals().JobRunner().DismissFinished();
        CHECK(!keel::fs_exists(dstCsv.as_ref()));
        CHECK(!keel::fs_exists(keel::format("{}/run.m", rightDir.as_ref()).as_ref()));
        wb.ClearSelection(0u);
        wb.ClearSelection(1u);
    }

    ui.ClearCanvas();
}

} // namespace

int main() {
    TestNativeCommanderAsyncJobsAndInspector();
    if (g_failures == 0) {
        keel::println("[PASS] test_cmdeck_commander (0 failures)");
        return 0;
    }
    keel::eprintln("[FAIL] test_cmdeck_commander ({} failures)", g_failures);
    return 1;
}
