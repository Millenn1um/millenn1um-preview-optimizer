// SPDX-License-Identifier: GPL-2.0-or-later
// Millenn1um Preview Optimizer v0.2.1, integrated Windows x64 Program preview.
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <graphics/graphics.h>
#include <util/bmem.h>

#include "preview_core.hpp"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QFrame>
#include <QMenu>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QGridLayout>
#include <QHideEvent>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSizePolicy>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <atomic>
#include <chrono>
#include <cstdint>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_name(void) { return "Millenn1um Preview Optimizer"; }
MODULE_EXPORT const char *obs_module_description(void) {
    return "A frame-limited GPU-only Program preview integrated in the OBS canvas area.";
}

namespace {
constexpr char kDockID[] = "millenn1um.preview.optimizer";
constexpr char kName[] = "Millenn1um Preview Optimizer";

// A dedicated native surface: Qt never paints over the OBS swapchain.
// The swapchain resolution is independent of the dock's on-screen size.
class RenderSurface final : public QWidget {
public:
    explicit RenderSurface(QWidget *parent) : QWidget(parent) {
        setAttribute(Qt::WA_DontCreateNativeAncestors);
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_PaintOnScreen);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAutoFillBackground(false);
    }
    QPaintEngine *paintEngine() const override { return nullptr; }
};

class PreviewHost final : public QWidget {
    int width_ = 640, height_ = 360;
public:
    RenderSurface *surface;
    explicit PreviewHost(QWidget *parent) : QWidget(parent), surface(new RenderSurface(this)) {
        setMinimumSize(0, 0);
        setAttribute(Qt::WA_StyledBackground);
        setStyleSheet("background: #151515;");
        surface->hide();
    }
    void setAspect(int w, int h) {
        width_ = w; height_ = h; placeSurface();
    }
    void placeSurface() {
        const auto r = millenn1um::fit_rect(width(), height(), width_, height_);
        surface->setGeometry(r.x, r.y, r.width, r.height);
    }
protected:
    void resizeEvent(QResizeEvent *e) override {
        QWidget::resizeEvent(e);
        placeSurface();
    }
};

class PreviewDock final : public QWidget {
    // The preview is a child of OBS's disabled-preview placeholder, never a
    // replacement/deletion of the original OBSBasicPreview widget.
    QPointer<PreviewHost> host_;
    QPointer<QWidget> mainWindow_;
    QPointer<QFrame> placeholder_;
    QPointer<QPushButton> nativeButton_;
    QPointer<QAction> toolsAction_;
    QPointer<QPushButton> switchButton_;
    QMetaObject::Connection placeholderDestroyed_;
    bool nativeButtonWasHidden_ = false;
    bool lastUsedIntegrated_ = false;
    bool restoreNativeAfterStudio_ = false;
    bool startedUp_ = false;
    QString lastError_;
    QSpinBox *fps_, *width_, *height_;
    QComboBox *preset_;
    QPushButton *apply_, *toggle_;
    QCheckBox *resume_;
    QLabel *status_, *metrics_;
    QTimer monitor_;
    QString configPath_;

    // All display lifecycle operations occur on the UI thread.
    // The pointer is immutable while tick/draw callbacks are registered.
    // Only the video thread accesses cadence_; UI settings are atomic.
    obs_display_t *display_ = nullptr;
    bool tickRegistered_ = false, drawRegistered_ = false;
    bool requested_ = false, closing_ = false;
    int appliedW_ = 640, appliedH_ = 360;
    std::atomic<int> limit_{15};
    std::atomic<uint64_t> draws_{0};
    millenn1um::Cadence cadence_;
    uint64_t previousDraws_ = 0;
    std::chrono::steady_clock::time_point lastMeasure_{};

    static void tick(void *ptr, float seconds) {
        auto &d = *static_cast<PreviewDock *>(ptr);
        // Same video thread as OBS's subsequent render_displays().
        // Disable the whole display (including swapchain clear/present),
        // not just the drawing callback.
        obs_display_set_enabled(d.display_,
            d.cadence_.tick(double(seconds), d.limit_.load(std::memory_order_relaxed)));
    }

    static void draw(void *ptr, uint32_t cx, uint32_t cy) {
        auto &d = *static_cast<PreviewDock *>(ptr);
        // This texture belongs to OBS; no reference is retained past the callback.
        gs_texture_t *texture = obs_get_main_texture();
        if (!texture || !cx || !cy)
            return;

        const auto sw = gs_texture_get_width(texture);
        const auto sh = gs_texture_get_height(texture);
        if (!sw || !sh)
            return;
        const auto r = millenn1um::fit_rect(int(cx), int(cy), int(sw), int(sh));
        if (!r.width || !r.height)
            return;

        gs_viewport_push();
        gs_projection_push();
        gs_matrix_push();
        gs_matrix_identity();
        gs_set_viewport(r.x, r.y, r.width, r.height);
        gs_ortho(0.0f, float(sw), 0.0f, float(sh), -100.0f, 100.0f);
        obs_render_main_texture();
        gs_matrix_pop();
        gs_projection_pop();
        gs_viewport_pop();
        d.draws_.fetch_add(1, std::memory_order_relaxed);
    }

    void resetMetrics() {
        previousDraws_ = draws_.load(std::memory_order_relaxed);
        lastMeasure_ = std::chrono::steady_clock::now();
        metrics_->setText(QStringLiteral("Preview: measuring…"));
    }

    bool createDisplay() {
        if (display_)
            return true;
        if (!host_)
            return false;
        obs_video_info vi{};
        if (!obs_get_video_info(&vi)) {
            status_->setText(QStringLiteral("OBS video is not ready."));
            return false;
        }
        host_->setAspect(appliedW_, appliedH_);
        host_->surface->show();
        host_->placeSurface();

        gs_init_data info{};
#ifdef _WIN32
        info.window.hwnd = reinterpret_cast<void *>(host_->surface->winId());
#else
#error This prototype supports Windows x64 only.
#endif
        info.cx = uint32_t(appliedW_);
        info.cy = uint32_t(appliedH_);
        info.num_backbuffers = 2;
        info.format = GS_BGRA;
        info.zsformat = GS_ZS_NONE;
        info.adapter = 0;
        // The API uses OBS's existing graphics context; it does not switch GPUs.
        display_ = obs_display_create(&info, 0xff151515);
        if (!display_) {
            host_->surface->hide();
            status_->setText(QStringLiteral("Could not create preview display. See OBS log."));
            blog(LOG_WARNING, "[millenn1um-preview] Could not create display");
            return false;
        }
        cadence_.reset();
        obs_display_add_draw_callback(display_, draw, this);
        drawRegistered_ = true;
        obs_add_tick_callback(tick, this);
        tickRegistered_ = true;
        resetMetrics();
        return true;
    }

    void destroyDisplay() {
        // Never hold the graphics context while removing callbacks.
        // Removal synchronizes with callbacks on OBS's video thread.
        if (tickRegistered_) {
            obs_remove_tick_callback(tick, this);
            tickRegistered_ = false;
        }
        if (drawRegistered_) {
            obs_display_remove_draw_callback(display_, draw, this);
            drawRegistered_ = false;
        }
        if (display_) {
            obs_display_destroy(display_);
            display_ = nullptr;
        }
        if (host_) host_->surface->hide();
        metrics_->setText(QStringLiteral("Preview paused"));
    }

    void saveSettings() {
        if (configPath_.isEmpty())
            return;
        QDir().mkpath(QFileInfo(configPath_).absolutePath());
        QSettings cfg(configPath_, QSettings::IniFormat);
        cfg.setValue(QStringLiteral("preview/fps"), fps_->value());
        cfg.setValue(QStringLiteral("preview/width"), appliedW_);
        cfg.setValue(QStringLiteral("preview/height"), appliedH_);
        cfg.setValue(QStringLiteral("preview/restore"), resume_->isChecked());
        cfg.setValue(QStringLiteral("preview/integrated"), lastUsedIntegrated_);
    }

    void syncHostGeometry() {
        if (host_ && placeholder_) {
            host_->setGeometry(placeholder_->rect());
            host_->placeSurface();
            host_->raise();
        }
    }

    bool resolvePlaceholder() {
        mainWindow_ = static_cast<QWidget *>(obs_frontend_get_main_window());
        if (!mainWindow_) return false;
        // These are private Qt object names, checked against OBS 33.0.3.
        // Fail closed rather than touching an unknown OBS UI layout.
        auto *frame = mainWindow_->findChild<QFrame *>(QStringLiteral("previewDisabledWidget"));
        auto *container = mainWindow_->findChild<QWidget *>(QStringLiteral("previewContainer"));
        if (!frame || !container || frame->parentWidget() != container->parentWidget() ||
            !container->findChild<QWidget *>(QStringLiteral("preview")))
            return false;
        auto *button = frame->findChild<QPushButton *>(QStringLiteral("enablePreviewButton"));
        if (!button) return false;
        placeholder_ = frame;
        nativeButton_ = button;
        return true;
    }

    void openSettings() {
        if (auto *parentDock = qobject_cast<QDockWidget *>(parentWidget())) {
            parentDock->show();
            parentDock->raise();
        } else {
            show();
        }
    }

    void previewMenu(QWidget *source, const QPoint &point) {
        QMenu menu;
        auto *edit = menu.addAction(QStringLiteral("Switch to native preview (edit sources)"));
        auto *settings = menu.addAction(QStringLiteral("Preview Optimizer settings"));
        QAction *chosen = menu.exec(source->mapToGlobal(point));
        // Defer widget deletion until the native surface's menu signal returns.
        if (chosen == edit)
            QTimer::singleShot(0, this, [this]() { stop(true); });
        else if (chosen == settings)
            QTimer::singleShot(0, this, [this]() { openSettings(); });
    }

    void attachHost() {
        nativeButtonWasHidden_ = nativeButton_->isHidden();
        nativeButton_->hide();
        host_ = new PreviewHost(placeholder_.data());
        host_->setObjectName(QStringLiteral("Millenn1umIntegratedPreview"));
        host_->setAspect(appliedW_, appliedH_);
        placeholder_->installEventFilter(this);
        // Release the display if the OBS placeholder unexpectedly goes away.
        // Normal OBS exit releases it earlier, via the frontend event callback.
        placeholderDestroyed_ = connect(placeholder_.data(), &QObject::destroyed, this, [this]() {
            if (!requested_ || closing_) return;
            requested_ = false;
            destroyDisplay();
            host_.clear();
            placeholder_.clear();
            nativeButton_.clear();
            lastUsedIntegrated_ = false;
            saveSettings();
            monitor_.stop();
            QTimer::singleShot(0, this, [this]() {
                if (!closing_) updateStatus();
            });
        });
        auto addMenu = [this](QWidget *widget) {
            widget->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(widget, &QWidget::customContextMenuRequested, this,
                    [this, widget](const QPoint &point) { previewMenu(widget, point); });
        };
        addMenu(host_.data());
        addMenu(host_->surface);
        syncHostGeometry();
        host_->show();
        host_->raise();
    }

    void detachHost() {
        // Called only after callbacks and display have been removed.
        QObject::disconnect(placeholderDestroyed_);
        if (placeholder_) placeholder_->removeEventFilter(this);
        if (host_) delete host_.data();
        if (nativeButton_) nativeButton_->setVisible(!nativeButtonWasHidden_);
        host_.clear();
        nativeButton_.clear();
        placeholder_.clear();
    }

    bool shouldRender() const {
        return requested_ && !closing_ && host_ && placeholder_ && mainWindow_ &&
               mainWindow_->isVisible() && !mainWindow_->isMinimized() &&
               placeholder_->isVisible() && host_->isVisible() &&
               host_->width() > 0 && host_->height() > 0;
    }

    bool installPreviewSwitcher() {
        if (switchButton_) return true;
        if (closing_) return false;
        auto *window = static_cast<QWidget *>(obs_frontend_get_main_window());
        if (!window) return false;

        // OBS 33.0.3: canvasEditor is a direct item of the central
        // QVBoxLayout. Keep our button outside BOTH preview surfaces
        // so OBS switching visibility never hides the control.
        auto *canvas = window->findChild<QWidget *>(QStringLiteral("canvasEditor"));
        if (!canvas || !canvas->parentWidget()) return false;
        auto *parent = canvas->parentWidget();
        auto *layout = qobject_cast<QVBoxLayout *>(parent->layout());
        if (!layout || layout->indexOf(canvas) < 0 ||
            parent->objectName() != QStringLiteral("centralwidget"))
            return false;

        switchButton_ = new QPushButton(parent);
        switchButton_->setObjectName(QStringLiteral("Millenn1umPreviewModeSwitcher"));
        switchButton_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        switchButton_->setAutoDefault(false);
        connect(switchButton_.data(), &QPushButton::clicked,
                this, [this]() { toggleMode(); });
        layout->insertWidget(layout->indexOf(canvas) + 1, switchButton_.data(),
                             0, Qt::AlignRight);
        updateStatus();
        switchButton_->show();
        return true;
    }

    void updateStatus() {
        const bool studio = obs_frontend_preview_program_mode_active();
        toggle_->setEnabled(!studio || requested_);
        toggle_->setText(requested_ ? QStringLiteral("Switch to native preview")
                                    : QStringLiteral("Replace native preview"));
        if (switchButton_) {
            switchButton_->setEnabled(!studio || requested_);
            switchButton_->setText(requested_ ? QStringLiteral("Switch to native preview")
                                              : QStringLiteral("Switch to optimized preview"));
            switchButton_->setToolTip(studio
                ? QStringLiteral("Exit Studio Mode to use optimized preview.")
                : requested_
                    ? QStringLiteral("Restore the original OBS preview to edit sources.")
                    : QStringLiteral("Use the configured preview FPS and resolution."));
        }
        if (toolsAction_)
            toolsAction_->setText(requested_ ? QStringLiteral("Preview Optimizer: switch to native preview")
                                             : QStringLiteral("Preview Optimizer: use optimized preview"));
        if (!lastError_.isEmpty())
            status_->setText(lastError_);
        else if (studio)
            status_->setText(QStringLiteral("Exit Studio Mode to use integrated preview."));
        else if (display_ && requested_)
            status_->setText(QStringLiteral("Integrated preview active. Right-click it to edit sources or open settings."));
        else if (requested_)
            status_->setText(QStringLiteral("Integrated preview paused while OBS is hidden/minimized."));
        else
            status_->setText(QStringLiteral("Native OBS preview mode. Streaming and recording are independent."));
    }

    void stop(bool enableNative) {
        requested_ = false;
        destroyDisplay();
        detachHost();
        lastUsedIntegrated_ = false;
        saveSettings();
        if (enableNative) {
            if (!obs_frontend_preview_program_mode_active())
                obs_frontend_set_preview_enabled(true);
            else
                restoreNativeAfterStudio_ = true;
        }
        if (!isVisible()) monitor_.stop();
        updateStatus();
    }

    void fail(const QString &message) {
        lastError_ = message;
        // Native preview remains available even if integration is unsupported.
        stop(true);
        blog(LOG_WARNING, "[millenn1um-preview] Integrated preview could not start");
    }

    void begin() {
        if (closing_ || requested_) return;
        lastError_.clear();
        if (obs_frontend_preview_program_mode_active()) {
            lastError_ = QStringLiteral("Exit Studio Mode before replacing its preview.");
            lastUsedIntegrated_ = false;
            saveSettings();
            updateStatus();
            return;
        }
        if (!resolvePlaceholder()) {
            fail(QStringLiteral("Unsupported OBS preview layout. Native preview retained."));
            return;
        }
        requested_ = true;
        attachHost();
        // OBS itself hides the real preview and shows its placeholder.
        // The plugin never reparents or destroys the real editing preview.
        if (obs_frontend_preview_enabled())
            obs_frontend_set_preview_enabled(false);
        if (obs_frontend_preview_enabled()) {
            fail(QStringLiteral("OBS could not disable the native preview."));
            return;
        }
        host_->show();
        syncHostGeometry();
        lastUsedIntegrated_ = true;
        saveSettings();
        monitor_.start();
        QTimer::singleShot(0, this, [this]() { poll(); });
        updateStatus();
    }

    void toggleMode() {
        lastError_.clear();
        if (requested_) stop(true);
        else begin();
    }

    void poll() {
        if (closing_) return;
        if (requested_ && obs_frontend_preview_program_mode_active()) {
            stop(true);
            return;
        }
        // External hotkeys or "Enable Preview" win over the optimizer.
        if (requested_ && obs_frontend_preview_enabled()) {
            stop(false);
            return;
        }
        if (requested_ && (!host_ || !placeholder_)) {
            fail(QStringLiteral("OBS preview container is unavailable. Native preview restored."));
            return;
        }
        if (shouldRender() && !display_) {
            obs_video_info video{};
            if (!obs_get_video_info(&video))
                return; // startup or temporary graphics reconfiguration
            if (!createDisplay()) {
                fail(QStringLiteral("Could not start optimized display. Native preview restored."));
                return;
            }
        } else if (!shouldRender() && display_) {
            destroyDisplay();
        }
        if (display_) {
            const auto now = std::chrono::steady_clock::now();
            const double seconds = std::chrono::duration<double>(now - lastMeasure_).count();
            if (seconds >= 0.8) {
                const auto total = draws_.load(std::memory_order_relaxed);
                const double actual = double(total - previousDraws_) / seconds;
                uint32_t w = 0, h = 0;
                obs_display_size(display_, &w, &h);
                metrics_->setText(QStringLiteral("Preview: %1 FPS | %2 × %3 px")
                    .arg(actual, 0, 'f', 1).arg(w).arg(h));
                previousDraws_ = total;
                lastMeasure_ = now;
            }
        }
        updateStatus();
    }

public:
    PreviewDock() {
        setMinimumSize(220, 210);
        auto *layout = new QVBoxLayout(this);
        auto *settings = new QGridLayout;
        fps_ = new QSpinBox(this);
        fps_->setRange(1, 60);
        fps_->setSuffix(QStringLiteral(" FPS"));
        fps_->setValue(15);
        fps_->setKeyboardTracking(false);

        width_ = new QSpinBox(this);
        height_ = new QSpinBox(this);
        width_->setRange(160, 2560);
        height_->setRange(90, 1440);
        width_->setValue(640);
        height_->setValue(360);
        width_->setKeyboardTracking(false);
        height_->setKeyboardTracking(false);
        resume_ = new QCheckBox(QStringLiteral("Restore optimized preview on startup"), this);
        resume_->setChecked(true);
        preset_ = new QComboBox(this);
        preset_->addItem(QStringLiteral("Custom"), QSize());
        const QSize presets[] = {{320,180}, {480,270}, {640,360}, {854,480},
            {960,540}, {1280,720}, {1600,900}, {1920,1080}, {2560,1440}};
        for (const auto size : presets)
            preset_->addItem(QStringLiteral("%1 × %2").arg(size.width()).arg(size.height()), size);

        char *path = obs_module_config_path("preview.ini");
        if (path) {
            configPath_ = QString::fromUtf8(path);
            bfree(path);
        }
        if (!configPath_.isEmpty()) {
            const QSettings cfg(configPath_, QSettings::IniFormat);
            fps_->setValue(cfg.value(QStringLiteral("preview/fps"), 15).toInt());
            width_->setValue(cfg.value(QStringLiteral("preview/width"), 640).toInt());
            height_->setValue(cfg.value(QStringLiteral("preview/height"), 360).toInt());
            resume_->setChecked(cfg.value(QStringLiteral("preview/restore"), true).toBool());
            lastUsedIntegrated_ = cfg.value(QStringLiteral("preview/integrated"), false).toBool();
        }
        appliedW_ = width_->value();
        appliedH_ = height_->value();
        limit_.store(fps_->value(), std::memory_order_relaxed);
        const int presetIndex = preset_->findData(QSize(appliedW_, appliedH_));
        preset_->setCurrentIndex(presetIndex >= 0 ? presetIndex : 0);

        apply_ = new QPushButton(QStringLiteral("Apply resolution"), this);
        toggle_ = new QPushButton(QStringLiteral("Replace native preview"), this);
        status_ = new QLabel(this);
        status_->setWordWrap(true);
        metrics_ = new QLabel(QStringLiteral("Preview paused"), this);
        settings->addWidget(new QLabel(QStringLiteral("Preview FPS"), this), 0, 0);
        settings->addWidget(fps_, 0, 1, 1, 3);
        settings->addWidget(new QLabel(QStringLiteral("Resolution"), this), 1, 0);
        settings->addWidget(preset_, 1, 1, 1, 3);
        settings->addWidget(width_, 2, 1);
        settings->addWidget(new QLabel(QStringLiteral("×"), this), 2, 2);
        settings->addWidget(height_, 2, 3);
        settings->addWidget(apply_, 3, 0, 1, 4);
        layout->addLayout(settings);
        layout->addWidget(metrics_);
        layout->addWidget(toggle_);
        layout->addWidget(resume_);
        layout->addWidget(status_);

        connect(fps_, qOverload<int>(&QSpinBox::valueChanged), this, [this](int value) {
            limit_.store(value, std::memory_order_relaxed);
            saveSettings();
        });
        connect(preset_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
            const QSize size = preset_->itemData(index).toSize();
            if (size.isValid() && index != 0) {
                const QSignalBlocker a(width_), b(height_);
                width_->setValue(size.width());
                height_->setValue(size.height());
            }
        });
        const auto markCustom = [this](int) {
            const QSignalBlocker b(preset_);
            const int index = preset_->findData(QSize(width_->value(), height_->value()));
            preset_->setCurrentIndex(index >= 0 ? index : 0);
        };
        connect(width_, qOverload<int>(&QSpinBox::valueChanged), this, markCustom);
        connect(height_, qOverload<int>(&QSpinBox::valueChanged), this, markCustom);
        connect(apply_, &QPushButton::clicked, this, [this]() {
            appliedW_ = width_->value();
            appliedH_ = height_->value();
            if (host_) host_->setAspect(appliedW_, appliedH_);
            if (display_) {
                // Use explicit physical render-buffer dimensions; window resize
                // only changes the native surface geometry, not this resolution.
                obs_display_resize(display_, uint32_t(appliedW_), uint32_t(appliedH_));
                resetMetrics();
            }
            saveSettings();
            updateStatus();
        });
        connect(toggle_, &QPushButton::clicked, this, [this]() { toggleMode(); });
        connect(resume_, &QCheckBox::toggled, this, [this](bool) { saveSettings(); });
        monitor_.setInterval(500);
        connect(&monitor_, &QTimer::timeout, this, [this]() { poll(); });
        updateStatus();
    }

    ~PreviewDock() override {
        shutdown();
        if (toolsAction_) delete toolsAction_.data();
    }

    void installToolsAction() {
        toolsAction_ = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(kName));
        if (toolsAction_)
            connect(toolsAction_.data(), &QAction::triggered, this, [this]() { toggleMode(); });
        installPreviewSwitcher();
        updateStatus();
    }

    void onReady() {
        if (closing_ || startedUp_) return;
        startedUp_ = true;
        // Schedule after OBS finishes restoring its window and dock layout.
        QTimer::singleShot(0, this, [this]() {
            if (closing_) return;
            if (!installPreviewSwitcher())
                blog(LOG_WARNING, "[millenn1um-preview] Preview switch button unavailable; use Tools or the settings dock");
            if (!lastUsedIntegrated_ || requested_) return;
            if (resume_->isChecked()) begin();
            else stop(true);
        });
    }

    void onStudioModeEnabled() {
        if (closing_) return;
        if (requested_) stop(true);
        else updateStatus();
    }

    void onStudioModeDisabled() {
        if (!closing_ && restoreNativeAfterStudio_) {
            restoreNativeAfterStudio_ = false;
            obs_frontend_set_preview_enabled(true);
        }
        if (!closing_) updateStatus();
    }

    void onProfileChanging() {
        if (!closing_ && requested_) stop(true);
    }

    void shutdown() {
        if (closing_) return;
        closing_ = true;
        requested_ = false;
        monitor_.stop();
        destroyDisplay();
        detachHost();
        // Only remove the button owned by the plugin. OBS owns the layout.
        if (switchButton_) delete switchButton_.data();
        switchButton_.clear();
        // Leave the remembered mode intact. Do not call UI preview functions at
        // OBS exit (its frontend API is about to be destroyed).
    }

protected:
    void showEvent(QShowEvent *e) override {
        QWidget::showEvent(e);
        if (!closing_) {
            monitor_.start();
            QTimer::singleShot(0, this, [this]() { poll(); });
        }
    }
    void hideEvent(QHideEvent *e) override {
        // Closing the settings dock must not close the central preview.
        if (!requested_) monitor_.stop();
        QWidget::hideEvent(e);
    }
    bool eventFilter(QObject *watched, QEvent *e) override {
        if (!closing_ && watched == placeholder_.data()) {
            if (e->type() == QEvent::Resize)
                syncHostGeometry();
            else if (e->type() == QEvent::Show || e->type() == QEvent::Hide)
                QTimer::singleShot(0, this, [this]() { poll(); });
        }
        return QWidget::eventFilter(watched, e);
    }

};

QPointer<PreviewDock> dock;
bool added = false;
bool exiting = false;

void frontendEvent(enum obs_frontend_event event, void *data) {
    (void)data;
    if (!dock) return;
    if (event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN || event == OBS_FRONTEND_EVENT_EXIT) {
        exiting = true;
        dock->shutdown();
    } else if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
        dock->onReady();
    } else if (event == OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED) {
        dock->onStudioModeEnabled();
    } else if (event == OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED) {
        dock->onStudioModeDisabled();
    } else if (event == OBS_FRONTEND_EVENT_PROFILE_CHANGING) {
        dock->onProfileChanging();
    }
}
} // namespace

bool obs_module_load(void) {
    dock = new PreviewDock();
    if (!obs_frontend_add_dock_by_id(kDockID, kName, dock.data())) {
        delete dock.data();
        blog(LOG_WARNING, "[millenn1um-preview] Could not add dock");
        return false;
    }
    added = true;
    dock->installToolsAction();
    obs_frontend_add_event_callback(frontendEvent, nullptr);
    blog(LOG_INFO, "[millenn1um-preview] Integrated preview optimizer v0.2.1 loaded");
    return true;
}

void obs_module_unload(void) {
    if (dock) dock->shutdown();
    if (!exiting) {
        obs_frontend_remove_event_callback(frontendEvent, nullptr);
        if (added) obs_frontend_remove_dock(kDockID);
    }
    if (dock) delete dock.data();
    added = false;
}
