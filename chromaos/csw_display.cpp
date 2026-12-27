/*
 * Copyright (C) 2026 Project ChromaOS Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * csw-display: Native Qt6 Wayland/KWin display, input, clipboard & seamless window
 * frontend for ChromaOS Subsystem for Windows (CSW).
 *
 * Connects to csw-kernel (--session NAME) over its abstract Unix socket, maps the
 * zero-copy memfd framebuffer received via SCM_RIGHTS, repaints dirty rectangles at
 * native HiDPI resolution, translates Wayland keyboard/IME/mouse/wheel/clipboard
 * events, handles host xdg-open integration, and supports popping individual Windows
 * HWNDs out into standalone native KDE Plasma Wayland windows (v <hwnd> <w> <h>).
 */
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QCursor>
#include <QDebug>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QSocketNotifier>
#include <QTimer>
#include <QToolBar>
#include <QWheelEvent>
#include <QWidget>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

int connect_abstract(const std::string& name) {
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path + 1, name.c_str(), sizeof(addr.sun_path) - 2);
    socklen_t len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 +
                                           std::min(name.size(), sizeof(addr.sun_path) - 2));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), len) != 0) {
        ::close(fd);
        return -1;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

uint8_t qt_key_to_vk(int key, uint32_t native_vk) {
    if (key >= Qt::Key_A && key <= Qt::Key_Z) return static_cast<uint8_t>('A' + (key - Qt::Key_A));
    if (key >= Qt::Key_0 && key <= Qt::Key_9) return static_cast<uint8_t>('0' + (key - Qt::Key_0));
    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return static_cast<uint8_t>(0x70 + (key - Qt::Key_F1));
    switch (key) {
        case Qt::Key_Backspace: return 0x08;
        case Qt::Key_Tab:
        case Qt::Key_Backtab:   return 0x09;
        case Qt::Key_Return:
        case Qt::Key_Enter:     return 0x0D;
        case Qt::Key_Shift:     return 0x10;
        case Qt::Key_Control:   return 0x11;
        case Qt::Key_Alt:       return 0x12;
        case Qt::Key_Pause:     return 0x13;
        case Qt::Key_CapsLock:  return 0x14;
        case Qt::Key_Escape:    return 0x1B;
        case Qt::Key_Space:     return 0x20;
        case Qt::Key_PageUp:    return 0x21;
        case Qt::Key_PageDown:  return 0x22;
        case Qt::Key_End:       return 0x23;
        case Qt::Key_Home:      return 0x24;
        case Qt::Key_Left:      return 0x25;
        case Qt::Key_Up:        return 0x26;
        case Qt::Key_Right:     return 0x27;
        case Qt::Key_Down:      return 0x28;
        case Qt::Key_Print:     return 0x2C;
        case Qt::Key_Insert:    return 0x2D;
        case Qt::Key_Delete:    return 0x2E;
        case Qt::Key_Meta:      return 0x5B;
        case Qt::Key_Menu:      return 0x5D;
        case Qt::Key_NumLock:   return 0x90;
        case Qt::Key_ScrollLock:return 0x91;
        case Qt::Key_Semicolon:
        case Qt::Key_Colon:     return 0xBA;
        case Qt::Key_Equal:
        case Qt::Key_Plus:      return 0xBB;
        case Qt::Key_Comma:
        case Qt::Key_Less:      return 0xBC;
        case Qt::Key_Minus:
        case Qt::Key_Underscore:return 0xBD;
        case Qt::Key_Period:
        case Qt::Key_Greater:   return 0xBE;
        case Qt::Key_Slash:
        case Qt::Key_Question:  return 0xBF;
        case Qt::Key_QuoteLeft:
        case Qt::Key_AsciiTilde:return 0xC0;
        case Qt::Key_BracketLeft:
        case Qt::Key_BraceLeft: return 0xDB;
        case Qt::Key_Backslash:
        case Qt::Key_Bar:       return 0xDC;
        case Qt::Key_BracketRight:
        case Qt::Key_BraceRight:return 0xDD;
        case Qt::Key_Apostrophe:
        case Qt::Key_QuoteDbl:  return 0xDE;
        default: break;
    }
    (void)native_vk;
    return 0;
}

Qt::CursorShape idc_to_qt(int shape) {
    switch (shape) {
        case 0:     return Qt::BlankCursor;
        case 32513: return Qt::IBeamCursor;
        case 32514: return Qt::WaitCursor;
        case 32515: return Qt::CrossCursor;
        case 32642: return Qt::SizeFDiagCursor;
        case 32643: return Qt::SizeBDiagCursor;
        case 32644: return Qt::SizeHorCursor;
        case 32645: return Qt::SizeVerCursor;
        case 32646: return Qt::SizeAllCursor;
        case 32648: return Qt::ForbiddenCursor;
        case 32649: return Qt::PointingHandCursor;
        case 32650: return Qt::BusyCursor;
        case 32651: return Qt::WhatsThisCursor;
        default:    return Qt::ArrowCursor;
    }
}

std::string escape_clip(const QString& text) {
    QByteArray utf8 = text.toUtf8();
    std::string out;
    out.reserve(static_cast<size_t>(utf8.size()) + 16);
    for (char c : utf8) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') continue;
        else out += c;
    }
    return out;
}

QString unescape_clip(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            ++i;
            if (in[i] == 'n') out += '\n';
            else out += in[i];
        } else {
            out += in[i];
        }
    }
    return QString::fromUtf8(out.data(), static_cast<qsizetype>(out.size()));
}

}  // namespace

struct WinEntry {
    uint64_t hwnd = 0;
    bool minimized = false;
    QString program;
    QString title;
};

class CswSurfaceWindow : public QWidget {
public:
    CswSurfaceWindow(std::string session, uint64_t view_hwnd = 0, const QString& title = {},
                     bool auto_run_shell = false, const QStringList& launch_cmd = {})
        : session_(std::move(session)),
          view_hwnd_(view_hwnd),
          auto_run_shell_(auto_run_shell),
          launch_cmd_(launch_cmd) {
        setWindowTitle(title.isEmpty() ? QStringLiteral("适用于 ChromaOS 的 Windows 子系统") : title);
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_InputMethodEnabled, true);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        resize(view_hwnd_ ? QSize(1100, 740) : QSize(1440, 960));

        // Floating tablet helper pill (top-right): one-tap Plasma on-screen keyboard + seamless window pop-out
        toolbar_ = new QWidget(this);
        toolbar_->setStyleSheet(
            "QWidget { background: rgba(18, 24, 38, 185); border: 1px solid rgba(110, 145, 210, 90); border-radius: 14px; }"
            "QPushButton { background: transparent; color: #e8eef7; border: none; padding: 5px 10px; font-size: 13px; font-weight: 600; border-radius: 10px; }"
            "QPushButton:hover, QPushButton:pressed { background: rgba(59, 130, 246, 150); }");
        auto* hbox = new QHBoxLayout(toolbar_);
        hbox->setContentsMargins(4, 2, 4, 2);
        hbox->setSpacing(2);
        btn_osk_ = new QPushButton(QStringLiteral("⌨ 键盘"), toolbar_);
        btn_osk_->setFocusPolicy(Qt::NoFocus);
        btn_osk_->setToolTip(QStringLiteral("唤起/隐藏屏幕键盘 (Ctrl+Alt+K)"));
        connect(btn_osk_, &QPushButton::clicked, this, [this] { toggle_osk(); });
        hbox->addWidget(btn_osk_);
        if (!view_hwnd_) {
            auto* btn_pop = new QPushButton(QStringLiteral("⊞ 弹出"), toolbar_);
            btn_pop->setFocusPolicy(Qt::NoFocus);
            btn_pop->setToolTip(QStringLiteral("将 Windows 应用弹出为独立原生窗口 (Ctrl+Alt+P)"));
            connect(btn_pop, &QPushButton::clicked, this, [this, btn_pop] {
                show_window_popout_menu(btn_pop->mapToGlobal(QPoint(0, btn_pop->height())));
            });
            hbox->addWidget(btn_pop);
        }
        toolbar_->adjustSize();
        position_toolbar();
        toolbar_->raise();

        resize_timer_.setSingleShot(true);
        resize_timer_.setInterval(90);
        connect(&resize_timer_, &QTimer::timeout, this, [this] { send_size(); });

        if (!view_hwnd_) {
            connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
                if (ignore_clip_) return;
                QString txt = QGuiApplication::clipboard()->text();
                if (!txt.isEmpty() && txt != last_clip_) {
                    last_clip_ = txt;
                    send_line("p " + escape_clip(txt));
                }
            });
        }

        connect_timer_.setInterval(120);
        connect(&connect_timer_, &QTimer::timeout, this, [this] { try_connect(); });
        try_connect();
        if (fd_ < 0) connect_timer_.start();
    }

    ~CswSurfaceWindow() override { cleanup_conn(); }

    void spawn_program(const QStringList& parts) {
        if (parts.isEmpty()) return;
        std::string line = "r";
        for (const QString& p : parts) {
            line += '\t';
            line += p.toUtf8().toStdString();
        }
        send_line(line);
    }

protected:
    void paintEvent(QPaintEvent* ev) override {
        QPainter p(this);
        if (fb_ptr_ && fb_w_ > 0 && fb_h_ > 0) {
            QImage img(fb_ptr_ + fb_off_, fb_w_, fb_h_, fb_stride_, QImage::Format_RGB32);
            const qreal dpr = devicePixelRatioF();
            img.setDevicePixelRatio(dpr);
            const QRect r = ev->rect();
            const QRect src(
                std::max(0, static_cast<int>(std::floor(r.x() * dpr))),
                std::max(0, static_cast<int>(std::floor(r.y() * dpr))),
                std::min(fb_w_, static_cast<int>(std::ceil(r.width() * dpr)) + 2),
                std::min(fb_h_, static_cast<int>(std::ceil(r.height() * dpr)) + 2));
            p.drawImage(QRectF(src.x() / dpr, src.y() / dpr, src.width() / dpr, src.height() / dpr),
                        img, src);
        } else {
            p.fillRect(rect(), QColor(14, 18, 28));
            p.setPen(QColor(215, 224, 240));
            QFont f = p.font();
            f.setPointSize(14);
            p.setFont(f);
            p.drawText(rect(), Qt::AlignCenter,
                       fd_ < 0 ? QStringLiteral("正在连接适用于 ChromaOS 的 Windows 子系统内核…")
                               : QStringLiteral("正在启动 Windows 11 ARM64 子系统桌面…"));
        }
    }

    void resizeEvent(QResizeEvent* ev) override {
        QWidget::resizeEvent(ev);
        position_toolbar();
        if (fd_ >= 0) resize_timer_.start();
    }

    void focusInEvent(QFocusEvent* ev) override {
        QWidget::focusInEvent(ev);
        if (fd_ >= 0) send_line("f");
        QGuiApplication::inputMethod()->update(Qt::ImQueryAll);
    }

    void closeEvent(QCloseEvent* ev) override {
        if (view_hwnd_ && fd_ >= 0) {
            send_line("x " + std::to_string(view_hwnd_));
        }
        QWidget::closeEvent(ev);
    }

    void mousePressEvent(QMouseEvent* ev) override {
        setFocus(Qt::MouseFocusReason);
        if (ev->button() == Qt::MiddleButton && (ev->modifiers() & Qt::ControlModifier) && !view_hwnd_) {
            show_window_popout_menu(ev->globalPosition().toPoint());
            return;
        }
        send_pointer(ev->position(), ev->buttons());
    }
    void mouseReleaseEvent(QMouseEvent* ev) override {
        send_pointer(ev->position(), ev->buttons());
        // If Windows has an active text caret, tapping brings up Plasma virtual keyboard
        if (has_caret_ && ev->button() == Qt::LeftButton) {
            show_osk(false);
        }
    }
    void mouseMoveEvent(QMouseEvent* ev) override { send_pointer(ev->position(), ev->buttons()); }

    void wheelEvent(QWheelEvent* ev) override {
        QPoint ad = ev->angleDelta();
        if (ad.y() != 0) send_line("w " + std::to_string(ad.y()));
        if (ad.x() != 0) send_line("h " + std::to_string(ad.x()));
    }

    void keyPressEvent(QKeyEvent* ev) override {
        // Ctrl+Alt+P pops up seamless window picker
        if (!view_hwnd_ && ev->key() == Qt::Key_P &&
            (ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == (Qt::ControlModifier | Qt::AltModifier)) {
            show_window_popout_menu(QCursor::pos());
            return;
        }
        // Ctrl+Alt+K toggles Plasma on-screen keyboard
        if (ev->key() == Qt::Key_K &&
            (ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) == (Qt::ControlModifier | Qt::AltModifier)) {
            toggle_osk();
            return;
        }
        // Virtual keyboards (plasma-keyboard) may emit shifted ASCII symbols directly without Key_Shift
        QString txt = ev->text();
        const bool has_ctrl_alt = (ev->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) != 0;
        if (!has_ctrl_alt && !txt.isEmpty()) {
            const QChar ch = txt[0];
            if (ch.unicode() > 127 ||
                QStringLiteral("~!@#$%^&*()_+{}|:\"<>?").contains(ch)) {
                send_line("t " + txt.toUtf8().toStdString());
                return;
            }
        }
        uint8_t vk = qt_key_to_vk(ev->key(), ev->nativeVirtualKey());
        if (vk) {
            send_line("k " + std::to_string(vk) + " 1");
            return;
        }
        if (!txt.isEmpty() && !has_ctrl_alt) {
            send_line("t " + txt.toUtf8().toStdString());
        }
    }

    void keyReleaseEvent(QKeyEvent* ev) override {
        uint8_t vk = qt_key_to_vk(ev->key(), ev->nativeVirtualKey());
        if (vk) send_line("k " + std::to_string(vk) + " 0");
    }

    void inputMethodEvent(QInputMethodEvent* ev) override {
        // Handle virtual keyboard Backspace sent via Wayland text_input_v3 delete_surrounding_text
        if (ev->replacementLength() > 0) {
            int count = ev->replacementLength();
            for (int i = 0; i < count; ++i) {
                send_line("k 8 1");
                send_line("k 8 0");
            }
        }
        QString commit = ev->commitString();
        if (!commit.isEmpty()) send_line("t " + commit.toUtf8().toStdString());
        ev->accept();
    }

    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override {
        switch (query) {
            case Qt::ImEnabled:         return true;
            case Qt::ImCursorRectangle: return caret_rect_;
            case Qt::ImHints:           return static_cast<int>(Qt::ImhNone);
            case Qt::ImSurroundingText: return QStringLiteral(" ");
            case Qt::ImCursorPosition:  return 1;
            case Qt::ImAnchorPosition:  return 1;
            default:                    return QWidget::inputMethodQuery(query);
        }
    }

private:
    void position_toolbar() {
        if (!toolbar_) return;
        toolbar_->move(std::max(8, width() - toolbar_->width() - 14), 10);
        toolbar_->raise();
    }

    void show_osk(bool force_kwin) {
        setFocus(Qt::OtherFocusReason);
        QGuiApplication::inputMethod()->update(Qt::ImQueryAll);
        QGuiApplication::inputMethod()->show();
        if (force_kwin) {
            QProcess::startDetached(QStringLiteral("busctl"),
                {QStringLiteral("--user"), QStringLiteral("call"),
                 QStringLiteral("org.kde.KWin"), QStringLiteral("/VirtualKeyboard"),
                 QStringLiteral("org.kde.kwin.VirtualKeyboard"), QStringLiteral("forceActivate")});
        }
    }

    void toggle_osk() {
        auto* im = QGuiApplication::inputMethod();
        if (im->isVisible() || osk_forced_) {
            osk_forced_ = false;
            im->hide();
        } else {
            osk_forced_ = true;
            show_osk(true);
        }
    }
    void send_pointer(const QPointF& pos, Qt::MouseButtons btns) {
        if (fd_ < 0 || fb_w_ <= 0 || fb_h_ <= 0) return;
        const qreal dpr = devicePixelRatioF();
        int x = std::clamp(static_cast<int>(std::lround(pos.x() * dpr)), 0, fb_w_ - 1);
        int y = std::clamp(static_cast<int>(std::lround(pos.y() * dpr)), 0, fb_h_ - 1);
        unsigned mask = 0;
        if (btns & Qt::LeftButton) mask |= 1;
        if (btns & Qt::RightButton) mask |= 2;
        if (btns & Qt::MiddleButton) mask |= 4;
        send_line("m " + std::to_string(x) + " " + std::to_string(y) + " " + std::to_string(mask));
    }

    void send_size() {
        if (fd_ < 0) return;
        const qreal dpr = devicePixelRatioF();
        int w = std::max(640, static_cast<int>(std::lround(width() * dpr)));
        int h = std::max(400, static_cast<int>(std::lround(height() * dpr)));
        if (view_hwnd_)
            send_line("v " + std::to_string(view_hwnd_) + " " + std::to_string(w) + " " + std::to_string(h));
        else
            send_line("z " + std::to_string(w) + " " + std::to_string(h));
    }

    void send_line(const std::string& s) {
        if (fd_ < 0) return;
        std::string msg = s + "\n";
        const char* p = msg.data();
        size_t left = msg.size();
        while (left > 0) {
            ssize_t n = ::send(fd_, p, left, MSG_NOSIGNAL);
            if (n > 0) {
                p += n;
                left -= static_cast<size_t>(n);
            } else if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
                usleep(1000);
            } else {
                break;
            }
        }
    }

    void try_connect() {
        if (fd_ >= 0) return;
        fd_ = connect_abstract(session_);
        if (fd_ < 0) return;
        connect_timer_.stop();
        notifier_ = new QSocketNotifier(fd_, QSocketNotifier::Read, this);
        connect(notifier_, &QSocketNotifier::activated, this, [this] { on_readable(); });
        send_size();
        if (!view_hwnd_) {
            if (auto_run_shell_) spawn_program({QStringLiteral("pntshell.exe")});
            if (!launch_cmd_.isEmpty()) {
                QTimer::singleShot(1800, this, [this] { spawn_program(launch_cmd_); });
            }
        }
        update();
    }

    void map_framebuffer(int mem_fd, int w, int h, int stride, int offset) {
        if (fb_ptr_) {
            munmap(fb_ptr_, fb_map_size_);
            fb_ptr_ = nullptr;
        }
        if (fb_fd_ >= 0) ::close(fb_fd_);
        fb_fd_ = mem_fd;
        fb_w_ = w;
        fb_h_ = h;
        fb_stride_ = stride;
        fb_off_ = offset;
        fb_map_size_ = static_cast<size_t>(offset) + static_cast<size_t>(stride) * static_cast<size_t>(h);
        void* p = mmap(nullptr, fb_map_size_, PROT_READ, MAP_SHARED, fb_fd_, 0);
        if (p != MAP_FAILED) {
            fb_ptr_ = static_cast<uint8_t*>(p);
            update();
        }
    }

    void handle_line(const std::string& line, int& pending_fd) {
        if (line.empty()) return;
        char cmd = line[0];
        if (cmd == 'f') {
            int w = 0, h = 0, stride = 0, off = 0;
            if (std::sscanf(line.c_str() + 1, "%d %d %d %d", &w, &h, &stride, &off) == 4 && pending_fd >= 0) {
                map_framebuffer(pending_fd, w, h, stride, off);
                pending_fd = -1;
            }
        } else if (cmd == 'd') {
            int x = 0, y = 0, w = 0, h = 0;
            if (std::sscanf(line.c_str() + 1, "%d %d %d %d", &x, &y, &w, &h) == 4 && w > 0 && h > 0) {
                const qreal dpr = devicePixelRatioF();
                update(QRect(
                    static_cast<int>(std::floor(x / dpr)),
                    static_cast<int>(std::floor(y / dpr)),
                    static_cast<int>(std::ceil(w / dpr)) + 2,
                    static_cast<int>(std::ceil(h / dpr)) + 2));
            }
        } else if (cmd == 'q') {
            int shape = 1;
            if (std::sscanf(line.c_str() + 1, "%d", &shape) == 1) setCursor(idc_to_qt(shape));
        } else if (cmd == 'i') {
            int cx = 0, cy = 0, cw = 0, ch = 0;
            if (std::sscanf(line.c_str() + 1, "%d %d %d %d", &cx, &cy, &cw, &ch) == 4) {
                const bool active = (cw > 0 && ch > 0);
                const bool became_active = active && !has_caret_;
                has_caret_ = active;
                if (active) {
                    const qreal dpr = devicePixelRatioF();
                    caret_rect_ = QRect(static_cast<int>(cx / dpr), static_cast<int>(cy / dpr),
                                        std::max(2, static_cast<int>(cw / dpr)), std::max(12, static_cast<int>(ch / dpr)));
                    QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle | Qt::ImEnabled);
                    if (became_active && isActiveWindow()) {
                        show_osk(true);
                    }
                } else if (!osk_forced_) {
                    QGuiApplication::inputMethod()->hide();
                }
            }
        } else if (cmd == 'p' && line.size() >= 2 && !view_hwnd_) {
            QString txt = unescape_clip(line.substr(2));
            if (txt != last_clip_) {
                last_clip_ = txt;
                ignore_clip_ = true;
                QGuiApplication::clipboard()->setText(txt);
                ignore_clip_ = false;
            }
        } else if (cmd == 's' && line.size() > 2 && !view_hwnd_) {
            std::string rest = line.substr(2);
            size_t sp = rest.find(' ');
            if (sp != std::string::npos) {
                std::string verb = rest.substr(0, sp);
                QString target = QString::fromUtf8(rest.substr(sp + 1));
                if (verb == "open") {
                    QProcess::startDetached(QStringLiteral("xdg-open"), {target});
                } else if (verb == "share") {
                    QProcess::startDetached(QStringLiteral("dolphin"), {QStringLiteral("--select"), target});
                }
            }
        } else if (cmd == 'l' && line.size() > 2 && !view_hwnd_) {
            // l <hwnd> <min>\t<prog>\t<title>
            QString q = QString::fromUtf8(line.substr(2));
            QStringList tabs = q.split('\t');
            if (tabs.size() >= 3) {
                QStringList head = tabs[0].split(' ', Qt::SkipEmptyParts);
                if (head.size() >= 2) {
                    uint64_t hw = head[0].toULongLong();
                    windows_[hw] = WinEntry{hw, head[1].toInt() != 0, tabs[1], tabs[2]};
                }
            }
        } else if (cmd == '-' && !view_hwnd_) {
            uint64_t hw = std::strtoull(line.c_str() + 1, nullptr, 10);
            windows_.erase(hw);
        } else if (cmd == 'e' && view_hwnd_) {
            close();
        } else if (cmd == 'm' && view_hwnd_) {
            showMinimized();
        } else if (cmd == 'x' && !view_hwnd_) {
            close();
        }
    }

    void on_readable() {
        for (;;) {
            char buf[8192];
            char ctl[CMSG_SPACE(sizeof(int) * 4)] = {};
            iovec io{buf, sizeof buf};
            msghdr msg{};
            msg.msg_iov = &io;
            msg.msg_iovlen = 1;
            msg.msg_control = ctl;
            msg.msg_controllen = sizeof ctl;
            ssize_t n = ::recvmsg(fd_, &msg, MSG_CMSG_CLOEXEC);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) break;
                cleanup_conn();
                if (!view_hwnd_) close();
                return;
            }
            if (n == 0) {
                cleanup_conn();
                close();
                return;
            }
            int received_fd = -1;
            for (cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
                if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS &&
                    c->cmsg_len >= CMSG_LEN(sizeof(int))) {
                    std::memcpy(&received_fd, CMSG_DATA(c), sizeof(int));
                }
            }
            rx_buf_.append(buf, static_cast<size_t>(n));
            size_t nl = 0;
            while ((nl = rx_buf_.find('\n')) != std::string::npos) {
                std::string line = rx_buf_.substr(0, nl);
                rx_buf_.erase(0, nl + 1);
                handle_line(line, received_fd);
            }
            if (received_fd >= 0) ::close(received_fd);
        }
    }

    void show_window_popout_menu(const QPoint& global_pos) {
        QMenu menu(this);
        menu.setTitle(QStringLiteral("独立窗口弹出 (无缝模式)"));
        if (windows_.empty()) {
            menu.addAction(QStringLiteral("暂无可弹出的 Windows 窗口"))->setEnabled(false);
        } else {
            for (const auto& [hw, entry] : windows_) {
                QString lbl = QStringLiteral("弹出为原生窗口: %1 (%2)").arg(entry.title, entry.program);
                QAction* act = menu.addAction(lbl);
                connect(act, &QAction::triggered, this, [this, hw, title = entry.title] {
                    auto* child = new CswSurfaceWindow(session_, hw, title);
                    child->setAttribute(Qt::WA_DeleteOnClose);
                    child->show();
                });
            }
        }
        menu.exec(global_pos);
    }

    void cleanup_conn() {
        if (notifier_) {
            notifier_->setEnabled(false);
            notifier_->deleteLater();
            notifier_ = nullptr;
        }
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        if (fb_ptr_) {
            munmap(fb_ptr_, fb_map_size_);
            fb_ptr_ = nullptr;
        }
        if (fb_fd_ >= 0) {
            ::close(fb_fd_);
            fb_fd_ = -1;
        }
    }

    std::string session_;
    uint64_t view_hwnd_ = 0;
    bool auto_run_shell_ = false;
    QStringList launch_cmd_;
    int fd_ = -1;
    QSocketNotifier* notifier_ = nullptr;
    QTimer connect_timer_;
    QTimer resize_timer_;
    std::string rx_buf_;

    int fb_fd_ = -1;
    uint8_t* fb_ptr_ = nullptr;
    size_t fb_map_size_ = 0;
    int fb_w_ = 0, fb_h_ = 0, fb_stride_ = 0, fb_off_ = 0;

    QRect caret_rect_{0, 0, 2, 16};
    bool has_caret_ = false;
    bool osk_forced_ = false;
    QWidget* toolbar_ = nullptr;
    QPushButton* btn_osk_ = nullptr;
    QString last_clip_;
    bool ignore_clip_ = false;
    std::map<uint64_t, WinEntry> windows_;
};

int main(int argc, char** argv) {
    // Parse CSW arguments BEFORE QApplication: Qt intercepts and strips `--session <id>`!
    std::string session = "csw-session";
    if (const char* env_sess = std::getenv("CSW_SESSION"); env_sess && *env_sess) {
        session = env_sess;
    }
    bool run_shell = false;
    uint64_t view_hwnd = 0;
    QStringList launch_cmd;
    std::vector<char*> qt_argv;
    qt_argv.push_back(argv[0]);
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if ((a == "--socket" || a == "--session") && i + 1 < argc) {
            session = argv[++i];
        } else if (a == "--shell") {
            run_shell = true;
        } else if (a == "--view" && i + 1 < argc) {
            view_hwnd = std::strtoull(argv[++i], nullptr, 10);
        } else if (a == "--run") {
            while (++i < argc) launch_cmd << QString::fromLocal8Bit(argv[i]);
            break;
        } else {
            qt_argv.push_back(argv[i]);
        }
    }
    int qt_argc = static_cast<int>(qt_argv.size());
    qt_argv.push_back(nullptr);

    QApplication app(qt_argc, qt_argv.data());
    app.setApplicationName(QStringLiteral("chromaos-subsystem-windows"));
    app.setApplicationDisplayName(QStringLiteral("适用于 ChromaOS 的 Windows 子系统"));

    CswSurfaceWindow win(session, view_hwnd, {}, run_shell, launch_cmd);
    win.show();
    return app.exec();
}
