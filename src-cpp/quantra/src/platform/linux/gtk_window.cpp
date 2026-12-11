#ifdef __linux__

#include "gtk_window.hpp"
#include <cstdio>

namespace quantra {

static gboolean on_delete_event(GtkWidget*, GdkEvent*, gpointer user_data) {
    auto* self = static_cast<GtkWindowImpl*>(user_data);
    if (self) {
        self->mark_closed();
        self->emit_window_event("closed");
    }
    return FALSE;
}

static void on_destroy(GtkWidget*, gpointer user_data) {
    auto* self = static_cast<GtkWindowImpl*>(user_data);
    if (self) {
        self->mark_closed();
        self->invoke_on_closed();
    }
}

static void on_window_state(GtkWidget*, GdkEventWindowState* event, gpointer user_data) {
    auto* self = static_cast<GtkWindowImpl*>(user_data);
    if (!self) return;
    if (event->changed_mask & GDK_WINDOW_STATE_ICONIFIED) {
        self->emit_window_event(event->new_window_state & GDK_WINDOW_STATE_ICONIFIED ? "minimize" : "restore");
    }
    if (event->changed_mask & GDK_WINDOW_STATE_MAXIMIZED) {
        self->emit_window_event(event->new_window_state & GDK_WINDOW_STATE_MAXIMIZED ? "maximize" : "unmaximize");
    }
    if (event->changed_mask & GDK_WINDOW_STATE_FOCUSED) {
        self->emit_window_event(event->new_window_state & GDK_WINDOW_STATE_FOCUSED ? "focus" : "blur");
    }
}

static gboolean on_configure(GtkWidget*, GdkEventConfigure* event, gpointer user_data) {
    auto* self = static_cast<GtkWindowImpl*>(user_data);
    if (self) {
        self->emit_window_event("resize", {{"width", event->width}, {"height", event->height}});
        self->emit_window_event("move", {{"x", event->x}, {"y", event->y}});
    }
    return FALSE;
}

GtkWindowImpl::GtkWindowImpl(const WindowOptions& options, const std::string& preload_script)
    : options_(options) {
    if (!gtk_init_check(nullptr, nullptr)) {
        return;
    }

    window_ = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(window_), options.title.c_str());
    gtk_window_set_default_size(GTK_WINDOW(window_), options.width, options.height);
    gtk_window_set_resizable(GTK_WINDOW(window_), options.resizable ? TRUE : FALSE);
    gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
    if (options.frameless) {
        gtk_window_set_decorated(GTK_WINDOW(window_), FALSE);
    }

    g_signal_connect(window_, "delete-event", G_CALLBACK(on_delete_event), this);
    g_signal_connect(window_, "destroy", G_CALLBACK(on_destroy), this);
    g_signal_connect(window_, "window-state-event", G_CALLBACK(on_window_state), this);
    g_signal_connect(window_, "configure-event", G_CALLBACK(on_configure), this);

    webview_ = std::make_shared<WebKitImpl>(window_);
    webview_->initialize(options, preload_script);

    if (!options.dev_url.empty()) {
        webview_->navigate(options.dev_url);
    } else if (!options.url.empty()) {
        webview_->navigate(options.url);
    } else if (!options.dist_path.empty()) {
        webview_->navigate("app://" + options.custom_scheme_host + "/index.html");
    }

    if (options.fullscreen) {
        gtk_window_fullscreen(GTK_WINDOW(window_));
    }
}

GtkWindowImpl::~GtkWindowImpl() {
    if (window_) {
        gtk_widget_destroy(window_);
    }
}

void GtkWindowImpl::show() {
    if (window_) gtk_widget_show_all(window_);
}

void GtkWindowImpl::hide() {
    if (window_) gtk_widget_hide(window_);
}

void GtkWindowImpl::close() {
    if (window_) gtk_window_close(GTK_WINDOW(window_));
}

void GtkWindowImpl::set_title(const std::string& title) {
    if (window_) gtk_window_set_title(GTK_WINDOW(window_), title.c_str());
}

void GtkWindowImpl::set_size(int width, int height) {
    if (window_) gtk_window_resize(GTK_WINDOW(window_), width, height);
}

void GtkWindowImpl::set_fullscreen(bool fullscreen) {
    if (!window_) return;
    if (fullscreen) {
        gtk_window_fullscreen(GTK_WINDOW(window_));
    } else {
        gtk_window_unfullscreen(GTK_WINDOW(window_));
    }
}

void GtkWindowImpl::minimize() {
    if (window_) gtk_window_iconify(GTK_WINDOW(window_));
}

void GtkWindowImpl::maximize() {
    if (!window_) return;
    if (is_maximized_) {
        gtk_window_unmaximize(GTK_WINDOW(window_));
    } else {
        gtk_window_maximize(GTK_WINDOW(window_));
    }
}

void GtkWindowImpl::focus() {
    if (window_) gtk_window_present(GTK_WINDOW(window_));
}

void GtkWindowImpl::center() {
    if (window_) gtk_window_set_position(GTK_WINDOW(window_), GTK_WIN_POS_CENTER);
}

bool GtkWindowImpl::is_maximized() { return is_maximized_; }
bool GtkWindowImpl::is_minimized() { return is_minimized_; }

json GtkWindowImpl::get_position() {
    int x = 0, y = 0;
    if (window_) gtk_window_get_position(GTK_WINDOW(window_), &x, &y);
    return {{"x", x}, {"y", y}};
}

json GtkWindowImpl::get_size() {
    int w = 0, h = 0;
    if (window_) gtk_window_get_size(GTK_WINDOW(window_), &w, &h);
    return {{"width", w}, {"height", h}};
}

void GtkWindowImpl::start_drag() {
    if (!window_) return;
    // Frameless drag: begin a native move drag at the current pointer position
    GdkSeat* seat = gdk_display_get_default_seat(gdk_display_get_default());
    GdkDevice* dev = seat ? gdk_seat_get_pointer(seat) : nullptr;
    gint x = 0, y = 0;
    if (dev) gdk_device_get_position(dev, nullptr, &x, &y);
    gtk_window_begin_move_drag(GTK_WINDOW(window_), 1, x, y, GDK_CURRENT_TIME);
}

bool GtkWindowImpl::is_closed() const {
    return is_closed_;
}

void* GtkWindowImpl::get_native_handle() {
    return window_;
}

std::shared_ptr<IWebView> GtkWindowImpl::get_webview() {
    return webview_;
}

// ---------- extras ----------

void GtkWindowImpl::set_position(int x, int y) {
    if (window_) gtk_window_move(GTK_WINDOW(window_), x, y);
}

void GtkWindowImpl::set_always_on_top(bool flag) {
    if (window_) gtk_window_set_keep_above(GTK_WINDOW(window_), flag ? TRUE : FALSE);
}

void GtkWindowImpl::set_skip_taskbar(bool flag) {
    if (window_) gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window_), flag ? TRUE : FALSE);
}

void GtkWindowImpl::set_resizable(bool flag) {
    if (window_) gtk_window_set_resizable(GTK_WINDOW(window_), flag ? TRUE : FALSE);
}

// GtkStatusIcon is deprecated in GTK3 but still the only portable tray API
// that works without an AppIndicator dependency.
void GtkWindowImpl::set_tray(const std::string& icon_path, const std::string& tooltip) {
    if (tray_) remove_tray();
    tray_ = icon_path.empty()
        ? gtk_status_icon_new_from_icon_name("application-x-executable")
        : gtk_status_icon_new_from_file(icon_path.c_str());
    if (tray_ && !tooltip.empty()) {
        gtk_status_icon_set_tooltip_text(tray_, tooltip.c_str());
    }
    if (tray_) {
        g_signal_connect_swapped(tray_, "activate",
            G_CALLBACK(+[](gpointer d) {
                static_cast<GtkWindowImpl*>(d)->emit_window_event("tray:click");
            }), this);
        g_signal_connect(tray_, "popup-menu", G_CALLBACK(+[](GtkStatusIcon*, guint, guint32, gpointer d) {
            auto* self = static_cast<GtkWindowImpl*>(d);
            if (!self->tray_menu_items_.is_array()) return;
            GtkWidget* menu = gtk_menu_new();
            for (const auto& it : self->tray_menu_items_) {
                if (it.value("type", "") == "separator") {
                    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
                    continue;
                }
                std::string label = it.value("label", it.value("id", ""));
                std::string id = it.value("id", label);
                GtkWidget* mi = gtk_menu_item_new_with_label(label.c_str());
                gtk_widget_set_sensitive(mi, it.value("enabled", true));
                g_object_set_data_full(G_OBJECT(mi), "quantra-id", g_strdup(id.c_str()), g_free);
                g_signal_connect(mi, "activate", G_CALLBACK(+[](GtkMenuItem* item, gpointer d) {
                    const gchar* mid = (const gchar*)g_object_get_data(G_OBJECT(item), "quantra-id");
                    if (mid) static_cast<GtkWindowImpl*>(d)->emit_tray_menu(mid);
                }), self);
                gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
            }
            gtk_widget_show_all(menu);
            gtk_menu_popup_at_pointer(GTK_MENU(menu), nullptr);
        }), this);
    }
}

void GtkWindowImpl::remove_tray() {
    if (tray_) {
        g_object_unref(tray_);
        tray_ = nullptr;
    }
}

void GtkWindowImpl::set_tray_menu(const json& items) {
    if (items.is_array()) tray_menu_items_ = items;
}

void GtkWindowImpl::set_menu(const json& menu) {
    // A real GtkMenuBar needs the webview reparented into a GtkVBox —
    // tracked as a follow-up; keep the items for future use.
    (void)menu;
    fprintf(stderr, "[Quantra] quantra:menu_set is not yet implemented on Linux\n");
}

void GtkWindowImpl::notify(const std::string& title, const std::string& body) {
    // notify-send via g_spawn — works on any freedesktop-compliant DE without libnotify.
    gchar* quoted_t = g_shell_quote(title.c_str());
    gchar* quoted_b = g_shell_quote(body.c_str());
    gchar* cmd = g_strdup_printf("notify-send %s %s", quoted_t, quoted_b);
    g_spawn_command_line_async(cmd, nullptr);
    g_free(quoted_t); g_free(quoted_b); g_free(cmd);
}

} // namespace quantra

#endif // __linux__
