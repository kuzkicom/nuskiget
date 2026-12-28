// SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
// SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
#pragma once
#include "platform/safe_open_and_scanner.h"
#include "ui/controls.h"
#include "ui/panels.h"
#include "ui/workbench_window.h"

namespace fractureget::dialogs {
using namespace controls;
using Host = WorkbenchWindow;
using Strings = std::vector<std::string>;
class Form final : public ModalDialog {
    EventLoop &loop_;
    EventLoop::TimerId timer_{};
    bool submitting_{};

  public:
    Host &host;
    std::function<bool()> submit;
    std::string key;
    Form(Host &w, std::string id, std::string title)
        : ModalDialog(title), loop_(w.app.loop()), host(w), key("dialog." + id) {
        semanticId = key;
        preferred.width = 670;
        button(buttonBar, key + ".cancel", "Cancel", [this] { reject(); });
    }
    ~Form() override { stop(); }
    void stop() {
        if (timer_)
            loop_.cancelTimer(std::exchange(timer_, 0));
    }
    void onDismiss(UiContext &c) override {
        stop();
        ModalDialog::onDismiss(c);
    }
    void confirm() {
        if (submitting_ || !visible || host.top() != this)
            return;
        submitting_ = true;
        auto weak = WeakRef(*this);
        auto &apply = submit;
        bool done = apply && apply();
        weak.invoke([&](Form &form) {
            form.submitting_ = false;
            if (done && form.visible && form.host.top() == &form)
                form.accept();
        });
    }
    bool onKey(const KeyEvent &e, UiContext &c) override {
        if (e.key == Key::Return) {
            if (submit)
                confirm();
            return true;
        }
        return ModalDialog::onKey(e, c);
    }
    void action(std::string caption) {
        button(buttonBar, key + ".apply", caption, [this] { confirm(); }).variant =
            ButtonVariant::Primary;
    }
    bool fail(std::string msg) {
        host.notify(std::move(msg));
        return false;
    }
    FlexBox &field(Widget &parent, std::string id, std::string label) {
        auto &r = row(parent, key + "." + id + ".row");
        auto &l = child<Label>(r, key + "." + id + ".label", label);
        l.preferred.width = 170;
        l.flexShrink = 0;
        return r;
    }
    LineEdit &text(Widget &parent, std::string id, std::string label, std::string initial = {}) {
        return edit(field(parent, id, label), key + "." + id, label, initial);
    }
    CheckBox &check(Widget &parent, std::string id, std::string label, bool enabled = false) {
        return child<CheckBox>(parent, key + "." + id, label, enabled);
    }
    SpinBox &number(Widget &parent, std::string id, std::string label, double n, double min,
                    double max) {
        auto &box = child<SpinBox>(field(parent, id, label), key + "." + id, min, max, n);
        box.accessibleName = label;
        return box;
    }
    ComboBox &choice(Widget &parent, std::string id, std::string label, Strings items,
                     std::size_t i = 0) {
        auto &box = child<ComboBox>(field(parent, id, label), key + "." + id, items, i);
        box.accessibleName = label;
        box.flexGrow = 1;
        return box;
    }
    void picker(LineEdit &line, bool save = false) {
        button(*line.parent(), line.semanticId + ".browse", "Browse", [this, save, &line] {
            window::FileDialogOptions opts;
            opts.title = save ? "Save report" : "Choose download folder";
            auto done = [](LineEdit &target, std::optional<std::string> result) {
                if (result) {
                    target.setText(*result);
                    target.requestFrame();
                }
            };
            try {
                if (save)
                    (void)window::saveFileDialogAsync(host.fileWorkers(), host.app.loop(),
                                                      WeakRef(line), opts, done);
                else
                    (void)window::selectFolderDialogAsync(host.fileWorkers(), host.app.loop(),
                                                          WeakRef(line), opts, done);
            } catch (const std::length_error &) {
                host.notify("Too many pending file operations");
            }
        });
    }
    void countdown(bool power) {
        auto &remaining = child<Label>(body, key + ".remaining", "30 seconds remaining");
        auto now = loop_.now();
        timer_ = loop_.addTimer(
            250, true,
            [end = now + std::chrono::seconds(30), last = now, power, weak = WeakRef(*this),
             &remaining]() mutable {
                weak.invoke([&](Form &form) {
                    const auto current = form.loop_.now();
                    const auto elapsed = current - std::exchange(last, current);
                    if (!form.visible || form.host.top() != &form) {
                        end += elapsed;
                        return;
                    }
                    auto n = std::chrono::ceil<std::chrono::seconds>(end - current).count();
                    if (n > 0) {
                        remaining.accessibleName = std::to_string(n) + " seconds remaining";
                        remaining.requestFrame();
                        return;
                    }
                    form.stop();
                    if (form.host.headless) {
                        form.reject();
                        return;
                    }
                    if (power) {
                        if (!requestShutdown())
                            form.host.notify("Shutdown request failed");
                    } else
                        form.host.app.loop().quit();
                    form.reject();
                });
            });
    }
};
inline std::size_t index(const Strings &ids, const std::string &key) {
    auto it = std::find(ids.begin(), ids.end(), key);
    return it == ids.end() ? 0 : static_cast<std::size_t>(it - ids.begin());
}

void library(Form &);
void collections(Form &);
void dataFiles(Form &);
void grabLinks(Form &, std::string input);
} // namespace fractureget::dialogs
