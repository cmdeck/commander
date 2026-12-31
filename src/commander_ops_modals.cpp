#include "cmdeck/commander/commander_ops_modals.hpp"

#include "guikit/core.hpp"
#include "keel/format.h"
#include "keel/fs.h"

namespace cmdeck::commander {

bool CommanderOpsModals::IsAnyOpen() const noexcept {
    if (m_copyOpen || m_renameOpen || m_mkdirOpen || m_newFileOpen || m_deleteOpen || m_maskOpen) {
        return true;
    }
    return m_jobRunner.Snapshot().IsActive();
}

void CommanderOpsModals::OpenCopy(
    keel::StringRef srcName,
    keel::StringRef srcPath,
    bool isDir,
    keel::StringRef dstDefault
) {
    m_isBatchOp = false;
    m_batchItems.clear();
    m_copySrcName = keel::String::from(srcName);
    m_copySrcPath = keel::String::from(srcPath);
    m_copyIsDir = isDir;
    m_copyDstInput = keel::String::from(dstDefault);
    m_copyOpen = true;
}

void CommanderOpsModals::OpenBatchCopy(
    keel::ArrayRef<CommanderBatchItem> items,
    keel::StringRef dstDirDefault
) {
    m_isBatchOp = true;
    m_batchItems.clear();
    m_batchItems.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) {
        m_batchItems.push_back(items[i].Clone());
    }
    m_copyDstInput = keel::String::from(dstDirDefault);
    m_copyOpen = true;
}

void CommanderOpsModals::OpenRenMov(
    keel::StringRef srcName,
    keel::StringRef oldPath,
    bool isDir,
    keel::StringRef dstDefault
) {
    m_isBatchOp = false;
    m_batchItems.clear();
    m_renameSrcName = keel::String::from(srcName);
    m_renameOldPath = keel::String::from(oldPath);
    m_renameIsDir = isDir;
    m_renameNewInput = keel::String::from(dstDefault);
    m_renameOpen = true;
}

void CommanderOpsModals::OpenBatchMove(
    keel::ArrayRef<CommanderBatchItem> items,
    keel::StringRef dstDirDefault
) {
    m_isBatchOp = true;
    m_batchItems.clear();
    m_batchItems.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) {
        m_batchItems.push_back(items[i].Clone());
    }
    m_renameNewInput = keel::String::from(dstDirDefault);
    m_renameOpen = true;
}

void CommanderOpsModals::OpenMkdir() {
    m_mkdirNameInput.clear();
    m_mkdirOpen = true;
}

void CommanderOpsModals::OpenNewFile(keel::StringRef defaultName) {
    m_newFileNameInput = keel::String::from(defaultName);
    m_newFileOpen = true;
}

void CommanderOpsModals::OpenDelete(
    keel::StringRef targetName,
    keel::StringRef targetPath,
    bool isDir
) {
    m_isBatchOp = false;
    m_batchItems.clear();
    m_deleteTargetName = keel::String::from(targetName);
    m_deleteTargetPath = keel::String::from(targetPath);
    m_deleteIsDir = isDir;
    m_deleteOpen = true;
}

void CommanderOpsModals::OpenBatchDelete(keel::ArrayRef<CommanderBatchItem> items) {
    m_isBatchOp = true;
    m_batchItems.clear();
    m_batchItems.reserve(items.size());
    for (keel::usize i = 0u; i < items.size(); ++i) {
        m_batchItems.push_back(items[i].Clone());
    }
    m_deleteOpen = true;
}

void CommanderOpsModals::OpenSelectMask(bool selectMatches, keel::StringRef defaultMask) {
    m_maskSelectMode = selectMatches;
    if (m_maskInput.empty() && !defaultMask.empty()) {
        m_maskInput = keel::String::from(defaultMask);
    }
    m_maskOpen = true;
}

void CommanderOpsModals::Render(
    guikit::Context& ui,
    ICommanderVfs& vfs,
    keel::StringRef activePanePath,
    keel::StringRef oppositePanePath,
    keel::StringRef leftPanePath,
    keel::StringRef rightPanePath,
    const CommanderOpsCallbacks& cbs
) {
    using namespace guikit;

    // 0. Check & Render Async Background Job Runner (Progress / Conflict / Completion)
    const CommanderJobSnapshot jobSnap = m_jobRunner.Snapshot();
    if (jobSnap.IsFinished()) {
        const keel::StringRef targetSelLeft =
            (leftPanePath == jobSnap.resultTargetDir.as_ref()) ? jobSnap.resultTargetName.as_ref() : keel::StringRef{};
        const keel::StringRef targetSelRight =
            (rightPanePath == jobSnap.resultTargetDir.as_ref()) ? jobSnap.resultTargetName.as_ref() : keel::StringRef{};
        if (cbs.onBatchJobCompleted && jobSnap.state == CommanderJobState::Succeeded) {
            cbs.onBatchJobCompleted();
        }
        if (cbs.onReloadPanes) {
            cbs.onReloadPanes(targetSelLeft, targetSelRight);
        }
        if (cbs.onStatus) {
            if (jobSnap.state == CommanderJobState::Succeeded) {
                const char* verb = (jobSnap.kind == CommanderJobKind::Copy) ? "Copied"
                                 : (jobSnap.kind == CommanderJobKind::Move) ? "Moved / renamed"
                                                                            : "Deleted";
                cbs.onStatus(keel::format("{} ({} items)", verb, jobSnap.filesDone).as_ref(), false);
            } else if (jobSnap.state == CommanderJobState::Cancelled) {
                cbs.onStatus("File operation cancelled", false);
            } else {
                cbs.onStatus(
                    jobSnap.errorMsg.empty() ? keel::StringRef("File operation failed") : jobSnap.errorMsg.as_ref(),
                    true
                );
            }
        }
        m_jobRunner.DismissFinished();
    } else if (jobSnap.IsActive()) {
        bool keepOpen = true;
        ModalOptions popts{};
        popts.closeOnBackdrop = false;
        popts.closeOnEscape = false;
        if (auto pmodal = Modal(ui, keepOpen, popts)) {
            auto card = Card(ui, CardOptions{
                .gap = 10.0f,
                .padding = Padding::All(18.0f),
                .width = AxisSize::Fixed(480.0f),
                .height = SizeMode::Fit,
                .surface = SurfaceRole::Popup,
            });
            keel::discard(card);

            const char* title = (jobSnap.kind == CommanderJobKind::Copy) ? "Copying Files..."
                              : (jobSnap.kind == CommanderJobKind::Move) ? "Moving Files..."
                                                                         : "Deleting Files...";
            Heading(ui, HeadingOptions{.label = title, .level = HeadingLevel::H3});

            if (!jobSnap.currentItem.empty()) {
                Text(ui, jobSnap.currentItem.as_ref(), TextOptions{
                    .role = TextRole::CodeSmall,
                    .variant = UiVariant::Muted,
                });
            }

            keel::f64 ratio = 0.0;
            if (jobSnap.bytesTotal > 0u) {
                ratio = keel::as<keel::f64>(jobSnap.bytesDone) / keel::as<keel::f64>(jobSnap.bytesTotal);
            } else if (jobSnap.filesTotal > 0u) {
                ratio = keel::as<keel::f64>(jobSnap.filesDone) / keel::as<keel::f64>(jobSnap.filesTotal);
            }
            if (ratio > 1.0) ratio = 1.0;

            ProgressBar(ui, ratio, ProgressBarOptions{
                .indeterminate = (jobSnap.bytesTotal == 0u && jobSnap.filesTotal == 0u),
                .size = UiSize::Sm,
                .variant = UiVariant::Primary,
            });

            {
                char bDone[40]{};
                char bTot[40]{};
                char spd[40]{};
                auto statsRow = Row(ui, RowOptions{.align = Alignment::Center, .width = SizeMode::Stretch});
                keel::discard(statsRow);
                Text(ui, ui.Format("Items: {} / {}", jobSnap.filesDone, jobSnap.filesTotal),
                     TextOptions{.role = TextRole::CodeSmall, .variant = UiVariant::Muted});
                Spacer(ui);
                if (jobSnap.bytesTotal > 0u) {
                    Text(ui, ui.Format(
                        "{} / {}{}",
                        FormatBytesCompact(jobSnap.bytesDone, bDone, sizeof(bDone)),
                        FormatBytesCompact(jobSnap.bytesTotal, bTot, sizeof(bTot)),
                        jobSnap.throughputBytesPerSec > 1024.0
                            ? ui.Format("  ({}/s)", FormatBytesCompact(keel::as<keel::u64>(jobSnap.throughputBytesPerSec), spd, sizeof(spd)))
                            : keel::StringRef{}
                    ), TextOptions{.role = TextRole::CodeSmall, .variant = UiVariant::Muted});
                }
            }

            if (jobSnap.state == CommanderJobState::PausedConflict) {
                Separator(ui);
                Text(ui, "Target file already exists:", TextOptions{
                    .role = TextRole::LabelSmall,
                    .variant = UiVariant::Warning,
                });
                Text(ui, jobSnap.conflictPath.as_ref(), TextOptions{.role = TextRole::CodeSmall});

                auto cbtns = Row(ui, RowOptions{.gap = 6.0f, .justify = Justify::End});
                keel::discard(cbtns);
                if (Button(ui, ButtonOptions{.text = "Overwrite", .size = UiSize::Sm, .variant = UiVariant::Warning}).clicked) {
                    m_jobRunner.ResolveConflict(CommanderConflictChoice::Overwrite);
                }
                if (Button(ui, ButtonOptions{.text = "Overwrite All", .size = UiSize::Sm, .style = ButtonStyle::Soft, .variant = UiVariant::Warning}).clicked) {
                    m_jobRunner.ResolveConflict(CommanderConflictChoice::OverwriteAll);
                }
                if (Button(ui, ButtonOptions{.text = "Skip", .size = UiSize::Sm, .style = ButtonStyle::Soft}).clicked) {
                    m_jobRunner.ResolveConflict(CommanderConflictChoice::Skip);
                }
                if (Button(ui, ButtonOptions{.text = "Skip All", .size = UiSize::Sm, .style = ButtonStyle::Soft}).clicked) {
                    m_jobRunner.ResolveConflict(CommanderConflictChoice::SkipAll);
                }
                if (Button(ui, ButtonOptions{.text = "Cancel", .size = UiSize::Sm, .style = ButtonStyle::Ghost}).clicked) {
                    m_jobRunner.RequestCancel();
                }
            } else {
                auto btns = Row(ui, RowOptions{.gap = 8.0f, .justify = Justify::End});
                keel::discard(btns);
                if (Button(ui, ButtonOptions{.text = "Cancel", .size = UiSize::Sm, .style = ButtonStyle::Soft, .variant = UiVariant::Danger}).clicked) {
                    m_jobRunner.RequestCancel();
                }
            }
        }
        ui.RequestRepaint(2);
    }

    // F5 Copy Modal
    if (auto modal = Modal(ui, m_copyOpen)) {
        auto card = Card(ui, CardOptions{
            .gap = 10.0f,
            .padding = Padding::All(18.0f),
            .width = AxisSize::Fixed(450.0f),
            .height = SizeMode::Fit,
            .surface = SurfaceRole::Popup,
        });
        keel::discard(card);
        Heading(ui, HeadingOptions{.label = "Copy (F5)", .level = HeadingLevel::H3});
        if (m_isBatchOp) {
            Text(ui, ui.Format("Copy {} selected items to folder:", m_batchItems.size()),
                 TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Muted});
        } else {
            Text(ui, ui.Format("Copy '{}' to:", m_copySrcName.as_ref()),
                 TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Muted});
        }
        const auto inp = InputField(ui, m_copyDstInput, InputFieldOptions{.placeholder = "Destination path..."});
        auto btns = Row(ui, RowOptions{.gap = 8.0f, .justify = Justify::End, .height = AxisSize::Fit()});
        keel::discard(btns);
        if (Button(ui, ButtonOptions{.text = "Cancel", .style = ButtonStyle::Ghost}).clicked) {
            modal.Close();
        }
        if ((Button(ui, ButtonOptions{.text = "Copy", .variant = UiVariant::Primary}).clicked || inp.submitted) &&
            !m_copyDstInput.as_ref().trim().empty()) {
            keel::String dst = vfs.NormalizePath(oppositePanePath, m_copyDstInput.as_ref());
            if (m_isBatchOp) {
                keel::discard(m_jobRunner.StartBatchCopy(vfs, m_batchItems.as_ref(), dst.as_ref()));
            } else {
                bool dstIsDir = false;
                if (vfs.PathExists(dst.as_ref(), dstIsDir) && dstIsDir && dst != m_copySrcPath) {
                    dst = vfs.JoinPath(dst.as_ref(), m_copySrcName.as_ref());
                }
                keel::discard(m_jobRunner.StartCopy(vfs, m_copySrcPath.as_ref(), m_copyIsDir, dst.as_ref()));
            }
            modal.Close();
            ui.RequestRepaint(2);
        }
    }

    // F6 Rename / Move Modal
    if (auto modal = Modal(ui, m_renameOpen)) {
        auto card = Card(ui, CardOptions{
            .gap = 10.0f,
            .padding = Padding::All(18.0f),
            .width = AxisSize::Fixed(450.0f),
            .height = SizeMode::Fit,
            .surface = SurfaceRole::Popup,
        });
        keel::discard(card);
        Heading(ui, HeadingOptions{.label = m_isBatchOp ? "Move Selected (F6)" : "Rename / Move (F6)", .level = HeadingLevel::H3});
        if (m_isBatchOp) {
            Text(ui, ui.Format("Move {} selected items to folder:", m_batchItems.size()),
                 TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Muted});
        } else {
            Text(ui, ui.Format("Rename or move '{}' to:", m_renameSrcName.as_ref()),
                 TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Muted});
        }
        const auto inp = InputField(ui, m_renameNewInput, InputFieldOptions{.placeholder = "New name or destination path"});
        if (!m_isBatchOp) {
            auto presets = Row(ui, RowOptions{.gap = 6.0f, .align = Alignment::Center, .height = AxisSize::Fit()});
            keel::discard(presets);
            if (Button(ui, ButtonOptions{.text = "Same Folder (Rename)", .size = UiSize::Xs, .style = ButtonStyle::Soft}).clicked) {
                m_renameNewInput = m_renameSrcName.clone();
            }
            if (Button(ui, ButtonOptions{.text = "Opposite Pane (Move)", .size = UiSize::Xs, .style = ButtonStyle::Soft}).clicked) {
                m_renameNewInput = vfs.JoinPath(oppositePanePath, m_renameSrcName.as_ref());
            }
        }
        auto btns = Row(ui, RowOptions{.gap = 8.0f, .justify = Justify::End, .height = AxisSize::Fit()});
        keel::discard(btns);
        if (Button(ui, ButtonOptions{.text = "Cancel", .style = ButtonStyle::Ghost}).clicked) {
            modal.Close();
        }
        if ((Button(ui, ButtonOptions{.text = "Apply", .variant = UiVariant::Primary}).clicked || inp.submitted) &&
            !m_renameNewInput.as_ref().trim().empty()) {
            if (m_isBatchOp) {
                const keel::String dstDir = vfs.NormalizePath(oppositePanePath, m_renameNewInput.as_ref());
                keel::discard(m_jobRunner.StartBatchMove(vfs, m_batchItems.as_ref(), dstDir.as_ref()));
            } else {
                const keel::String baseDir = vfs.ParentPath(m_renameOldPath.as_ref());
                keel::String newPath = vfs.NormalizePath(baseDir.as_ref(), m_renameNewInput.as_ref());
                bool dstIsDir = false;
                if (vfs.PathExists(newPath.as_ref(), dstIsDir) && dstIsDir && newPath != m_renameOldPath) {
                    newPath = vfs.JoinPath(newPath.as_ref(), m_renameSrcName.as_ref());
                }
                keel::discard(m_jobRunner.StartMove(vfs, m_renameOldPath.as_ref(), m_renameIsDir, newPath.as_ref()));
            }
            modal.Close();
            ui.RequestRepaint(2);
        }
    }

    // F7 Mkdir Modal
    if (auto modal = Modal(ui, m_mkdirOpen)) {
        auto card = Card(ui, CardOptions{
            .gap = 10.0f,
            .padding = Padding::All(18.0f),
            .width = AxisSize::Fixed(390.0f),
            .height = SizeMode::Fit,
            .surface = SurfaceRole::Popup,
        });
        keel::discard(card);
        Heading(ui, HeadingOptions{.label = "Create Directory (F7)", .level = HeadingLevel::H3});
        const auto inp = InputField(ui, m_mkdirNameInput, InputFieldOptions{.placeholder = "Folder name"});
        auto btns = Row(ui, RowOptions{.gap = 8.0f, .justify = Justify::End, .height = AxisSize::Fit()});
        keel::discard(btns);
        if (Button(ui, ButtonOptions{.text = "Cancel", .style = ButtonStyle::Ghost}).clicked) {
            modal.Close();
        }
        if ((Button(ui, ButtonOptions{.text = "Create", .variant = UiVariant::Primary}).clicked || inp.submitted) &&
            !m_mkdirNameInput.as_ref().trim().empty()) {
            const keel::String full = vfs.NormalizePath(activePanePath, m_mkdirNameInput.as_ref());
            const keel::Error e = vfs.MakeDir(full.as_ref());
            if (e.is_ok()) {
                const keel::String createdName = keel::String::from(keel::path_basename(full.as_ref()));
                const keel::String createdDir = vfs.ParentPath(full.as_ref());
                if (cbs.onReloadPanes) {
                    cbs.onReloadPanes(
                        (leftPanePath == createdDir.as_ref()) ? createdName.as_ref() : keel::StringRef{},
                        (rightPanePath == createdDir.as_ref()) ? createdName.as_ref() : keel::StringRef{}
                    );
                }
                if (cbs.onStatus) cbs.onStatus("Directory created", false);
            } else {
                if (cbs.onStatus) cbs.onStatus("mkdir failed", true);
            }
            modal.Close();
        }
    }

    // Shift+F4 New File Modal
    if (auto modal = Modal(ui, m_newFileOpen)) {
        auto card = Card(ui, CardOptions{
            .gap = 10.0f,
            .padding = Padding::All(18.0f),
            .width = AxisSize::Fixed(400.0f),
            .height = SizeMode::Fit,
            .surface = SurfaceRole::Popup,
        });
        keel::discard(card);
        Heading(ui, HeadingOptions{.label = "Create & Edit File (Shift+F4)", .level = HeadingLevel::H3});
        const auto inp = InputField(ui, m_newFileNameInput, InputFieldOptions{.placeholder = "File name (e.g. script.m)"});
        auto btns = Row(ui, RowOptions{.gap = 8.0f, .justify = Justify::End, .height = AxisSize::Fit()});
        keel::discard(btns);
        if (Button(ui, ButtonOptions{.text = "Cancel", .style = ButtonStyle::Ghost}).clicked) {
            modal.Close();
        }
        if ((Button(ui, ButtonOptions{.text = "Edit", .variant = UiVariant::Primary}).clicked || inp.submitted) &&
            !m_newFileNameInput.as_ref().trim().empty()) {
            const keel::String full = vfs.NormalizePath(activePanePath, m_newFileNameInput.as_ref());
            modal.Close();
            if (cbs.onCreateAndEditFile) {
                cbs.onCreateAndEditFile(full.as_ref());
            }
        }
    }

    // F8 Delete Modal
    if (auto modal = Modal(ui, m_deleteOpen)) {
        auto card = Card(ui, CardOptions{
            .gap = 10.0f,
            .padding = Padding::All(18.0f),
            .width = AxisSize::Fixed(420.0f),
            .height = SizeMode::Fit,
            .surface = SurfaceRole::Popup,
        });
        keel::discard(card);
        Heading(ui, HeadingOptions{.label = "Confirm Delete (F8)", .level = HeadingLevel::H3});
        if (m_isBatchOp) {
            Text(ui, ui.Format("Permanently delete {} selected items?", m_batchItems.size()),
                 TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Warning});
        } else {
            Text(ui, m_deleteTargetPath.as_ref(), TextOptions{.role = TextRole::CodeSmall});
            if (m_deleteIsDir) {
                Text(ui, "Directory and all its contents will be deleted.",
                     TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Warning});
            }
        }
        auto btns = Row(ui, RowOptions{.gap = 8.0f, .justify = Justify::End, .height = AxisSize::Fit()});
        keel::discard(btns);
        if (Button(ui, ButtonOptions{.text = "Cancel", .style = ButtonStyle::Ghost}).clicked) {
            modal.Close();
        }
        if (Button(ui, ButtonOptions{.text = "Delete", .variant = UiVariant::Danger}).clicked) {
            if (m_isBatchOp) {
                keel::discard(m_jobRunner.StartBatchDelete(vfs, m_batchItems.as_ref()));
            } else {
                keel::discard(m_jobRunner.StartDelete(vfs, m_deleteTargetPath.as_ref(), m_deleteIsDir));
            }
            modal.Close();
            ui.RequestRepaint(2);
        }
    }

    // `+` / `-` Select / Deselect by Wildcard Mask Modal
    if (auto modal = Modal(ui, m_maskOpen)) {
        auto card = Card(ui, CardOptions{
            .gap = 10.0f,
            .padding = Padding::All(18.0f),
            .width = AxisSize::Fixed(410.0f),
            .height = SizeMode::Fit,
            .surface = SurfaceRole::Popup,
        });
        keel::discard(card);
        Heading(ui, HeadingOptions{
            .label = m_maskSelectMode ? "Select Files by Mask (+)" : "Deselect Files by Mask (-)",
            .level = HeadingLevel::H3,
        });
        Text(ui, "Semicolon-separated wildcard patterns (e.g. *.mat;*.wav;*.dcm):",
             TextOptions{.role = TextRole::BodySmall, .variant = UiVariant::Muted});
        const auto inp = InputField(ui, m_maskInput, InputFieldOptions{.placeholder = "*.*"});
        auto btns = Row(ui, RowOptions{.gap = 8.0f, .justify = Justify::End, .height = AxisSize::Fit()});
        keel::discard(btns);
        if (Button(ui, ButtonOptions{.text = "Cancel", .style = ButtonStyle::Ghost}).clicked) {
            modal.Close();
        }
        if ((Button(ui, ButtonOptions{
                .text = m_maskSelectMode ? "Select" : "Deselect",
                .variant = UiVariant::Primary,
            }).clicked || inp.submitted) && !m_maskInput.as_ref().trim().empty()) {
            if (cbs.onApplyMask) {
                cbs.onApplyMask(m_maskInput.as_ref().trim(), m_maskSelectMode);
            }
            modal.Close();
        }
    }
}

} // namespace cmdeck::commander
