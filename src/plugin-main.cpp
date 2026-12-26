// SPDX-License-Identifier: GPL-2.0-or-later
// Millenn1um Preview Optimizer, experimental Windows x64 OBS dock.
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <graphics/graphics.h>
#include <util/bmem.h>

#include "preview_core.hpp"

#include <QComboBox>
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
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <atomic>
#include <chrono>
#include <cstdint>

OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_name(void) { return "Millenn1um Preview Optimizer"; }
MODULE_EXPORT const char *obs_module_description(void) {
    return "An optional, frame-limited GPU-only Program preview dock.";
}

namespace {
constexpr char kDockID[] = "millenn1um.preview.optimizer";
constexpr char kName[] = "Millenn1um Preview Optimizer";

// A dedicated native surface: Qt never paints over the OBS swapchain.
// The swapchain resolution is independent of the dock's on-screen size.
class RenderSurface final : public QWidget {
public:
    explicit RenderSurface(QWidget *parent) : QWidget(parent) {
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
        setMinimumSize(160, 90);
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
    PreviewHost *host_;
    QSpinBox *fps_, *width_, *height_;
    QComboBox *preset_;
    QPushButton *apply_, *toggle_, *native_;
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
        host_->surface->hide();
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
    }

    bool shouldRender() const {
        return requested_ && !closing_ && isVisible() && !window()->isMinimized();
    }

    void updateStatus() {
        const bool studio = obs_frontend_preview_program_mode_active();
        const bool native = obs_frontend_preview_enabled();
        native_->setEnabled(!studio);
        native_->setText(native ? QStringLiteral("Disable native preview")
                                : QStringLiteral("Enable native preview"));
        if (studio)
            status_->setText(QStringLiteral("Studio Mode: this dock shows Program only. "
                                            "For minimum load, exit Studio Mode."));
        else if (native && display_)
            status_->setText(QStringLiteral("Both previews are active. Disable the native "
                                            "preview to avoid duplicate display work."));
        else if (display_)
            status_->setText(QStringLiteral("Program preview active. Stream and recording settings unchanged."));
        else
            status_->setText(QStringLiteral("Start the optimized preview when ready."));
    }

    void stop() {
        requested_ = false;
        destroyDisplay();
        toggle_->setText(QStringLiteral("Start optimized preview"));
        updateStatus();
    }

    void poll() {
        if (closing_) return;
        if (shouldRender() && !display_) {
            if (!createDisplay()) {
                requested_ = false;
                toggle_->setText(QStringLiteral("Start optimized preview"));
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
        host_ = new PreviewHost(this);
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
        }
        appliedW_ = width_->value();
        appliedH_ = height_->value();
        limit_.store(fps_->value(), std::memory_order_relaxed);
        host_->setAspect(appliedW_, appliedH_);
        const int presetIndex = preset_->findData(QSize(appliedW_, appliedH_));
        preset_->setCurrentIndex(presetIndex >= 0 ? presetIndex : 0);

        apply_ = new QPushButton(QStringLiteral("Apply resolution"), this);
        toggle_ = new QPushButton(QStringLiteral("Start optimized preview"), this);
        native_ = new QPushButton(QStringLiteral("Disable native preview"), this);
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
        layout->addWidget(host_, 1);
        layout->addWidget(metrics_);
        layout->addWidget(toggle_);
        layout->addWidget(native_);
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
            host_->setAspect(appliedW_, appliedH_);
            if (display_) {
                // Use explicit physical render-buffer dimensions; window resize
                // only changes the native surface geometry, not this resolution.
                obs_display_resize(display_, uint32_t(appliedW_), uint32_t(appliedH_));
                resetMetrics();
            }
            saveSettings();
            updateStatus();
        });
        connect(toggle_, &QPushButton::clicked, this, [this]() {
            if (requested_) {
                stop();
                return;
            }
            requested_ = true;
            toggle_->setText(QStringLiteral("Stop optimized preview"));
            poll();
        });
        connect(native_, &QPushButton::clicked, this, [this]() {
            if (!obs_frontend_preview_program_mode_active())
                obs_frontend_set_preview_enabled(!obs_frontend_preview_enabled());
            updateStatus();
        });
        monitor_.setInterval(500);
        connect(&monitor_, &QTimer::timeout, this, [this]() { poll(); });
        updateStatus();
    }

    ~PreviewDock() override { shutdown(); }
    void shutdown() {
        if (closing_) return;
        closing_ = true;
        requested_ = false;
        monitor_.stop();
        destroyDisplay();
        // Native preview is never changed automatically on unload.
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
        monitor_.stop();
        if (!closing_) stop();
        QWidget::hideEvent(e);
    }
    bool event(QEvent *e) override {
        if (e->type() == static_cast<QEvent::Type>(QEvent::User + QEvent::Close) && !closing_)
            stop();
        return QWidget::event(e);
    }
};

QPointer<PreviewDock> dock;
bool added = false;
bool exiting = false;

void frontendEvent(enum obs_frontend_event event, void *data) {
    (void)data;
    if (event == OBS_FRONTEND_EVENT_EXIT) {
        exiting = true;
        if (dock) dock->shutdown();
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
    obs_frontend_add_event_callback(frontendEvent, nullptr);
    blog(LOG_INFO, "[millenn1um-preview] Experimental preview optimizer v0.1 loaded");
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
