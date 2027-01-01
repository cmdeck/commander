#include "cmdeck/commander/commander_workbench.hpp"

#include "guikit/core.hpp"
#include "guikit/native.hpp"

namespace {

class DesktopCommanderWindow final : public guikit::MainWindow {
public:
    DesktopCommanderWindow()
        : guikit::MainWindow({
              .title = "CMDeck Commander",
              .width = 1420,
              .height = 860,
              .minWidth = 720,
              .minHeight = 460,
              .initialThemeMode = guikit::ThemeMode::Dark
          }) {
        m_workbench.InspectSource().SetWakeCallback([this]() { this->WakeUp(); });
    }

    ~DesktopCommanderWindow() override {
        m_workbench.InspectSource().SetWakeCallback({});
    }

    cmdeck::commander::CommanderWorkbench& Workbench() noexcept { return m_workbench; }

protected:
    void OnRender(guikit::Context& ui) override {
        cmdeck::commander::CommanderHostHooks hooks{};
        hooks.onStatus = [this](keel::StringRef msg, bool isErr) {
            m_statusText = keel::String::from(msg);
            m_statusIsError = isErr;
        };

        auto col = guikit::Column(ui, {.gap = 0.0f, .width = guikit::SizeMode::Stretch, .height = guikit::SizeMode::Stretch});
        keel::discard(col);

        m_workbench.Render(ui, false, hooks);

        if (!m_statusText.empty()) {
            if (auto sb = guikit::StatusBar(ui, {.showResizeGrip = true, .size = guikit::UiSize::Sm})) {
                sb.Segment({
                    .text = m_statusText.as_ref(),
                    .dotColor = m_statusIsError
                        ? guikit::Color{239u, 68u, 68u, 255u}
                        : ui.GetThemePalette().accent,
                });
            }
        }
    }

private:
    cmdeck::commander::CommanderWorkbench m_workbench{};
    keel::String m_statusText{};
    bool m_statusIsError = false;
};

} // namespace

int main(int argc, char* argv[]) {
    DesktopCommanderWindow win{};
    if (argc >= 2 && argv[1] != nullptr && argv[1][0] != '-') {
        win.Workbench().SetPanePath(0u, keel::StringRef(argv[1]));
    }
    if (argc >= 3 && argv[2] != nullptr && argv[2][0] != '-') {
        win.Workbench().SetPanePath(1u, keel::StringRef(argv[2]));
    }
    return win.Run();
}
