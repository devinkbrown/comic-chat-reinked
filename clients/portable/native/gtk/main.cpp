// SPDX-License-Identifier: MIT
// Comic Chat for GTK 4: the original client's layout with native GTK
// widgets. The comic page comes from the shared engine; the connection uses
// GIO's GSocketClient, which races IPv6 and IPv4 (Happy Eyeballs, RFC 8305).
#include "../../comic_data.h"
#include "../comic_engine.h"
#include "../text_themes.h"
#include "../irc_session.h"
#include "../protected_bridge.h"
#include "../room_call.h"
#include "../script_host.h"
#include "../../portable_help.h"

#include <array>
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <chrono>
#include <functional>
#include <netinet/in.h>
#include <netinet/tcp.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace comic_native;

namespace {

const char* g_argv0 = nullptr;
struct SelfTest { std::string dir, host; int port = 0; bool active = false; int failures = 0; } g_selfTest;
// A self-test check: a failure is printed and makes the program exit 1.
void selfCheck(bool ok, const char* what) {
    if (ok) return;
    ++g_selfTest.failures;
    std::fprintf(stderr, "self-test check failed: %s\n", what);
}

// ---------------------------------------------------------------- settings
std::string configPath() {
    return std::string(g_get_user_config_dir()) + "/comic-chat/gtk.ini";
}
GKeyFile* loadConfig() {
    GKeyFile* file = g_key_file_new();
    g_key_file_load_from_file(file, configPath().c_str(), G_KEY_FILE_NONE, nullptr);
    return file;
}
void saveConfig(GKeyFile* file) {
    g_mkdir_with_parents((std::string(g_get_user_config_dir()) + "/comic-chat").c_str(), 0700);
    g_key_file_save_to_file(file, configPath().c_str(), nullptr);
}
std::string configString(const char* group, const char* key, const std::string& fallback = {}) {
    GKeyFile* file = loadConfig();
    gchar* value = g_key_file_get_string(file, group, key, nullptr);
    std::string out = value ? value : fallback;
    g_free(value);
    g_key_file_free(file);
    return out;
}
void setConfigString(const char* group, const char* key, const std::string& value) {
    GKeyFile* file = loadConfig();
    g_key_file_set_string(file, group, key, value.c_str());
    saveConfig(file);
    g_key_file_free(file);
}
std::vector<SavedServer> loadServers(const char* list = "servers") {
    GKeyFile* file = loadConfig();
    std::vector<SavedServer> out;
    const int count = g_key_file_get_integer(file, list, "count", nullptr);
    for (int i = 0; i < count; ++i) {
        const std::string group = std::string(list) + "-" + std::to_string(i);
        auto text = [&](const char* key) {
            gchar* v = g_key_file_get_string(file, group.c_str(), key, nullptr);
            std::string s = v ? v : "";
            g_free(v);
            return s;
        };
        SavedServer server;
        server.network = text("network");
        server.host = text("host");
        server.port = g_key_file_get_integer(file, group.c_str(), "port", nullptr);
        server.tls = g_key_file_get_boolean(file, group.c_str(), "tls", nullptr);
        server.channel = text("channel");
        server.insecure = g_key_file_get_boolean(file, group.c_str(), "insecure", nullptr);
        server.account = text("account");
        server.mechanism = text("mechanism");
        server.certificate = text("certificate");
        server.pin = text("pin");
        if (!server.host.empty()) out.push_back(server);
    }
    const bool saved = g_key_file_get_boolean(file, list, "saved", nullptr);
    g_key_file_free(file);
    if (out.empty() && !saved && std::string(list) == "servers") out = defaultServers();
    return out;
}
void saveServers(const std::vector<SavedServer>& servers, const char* list = "servers") {
    GKeyFile* file = loadConfig();
    g_key_file_set_integer(file, list, "count", int(servers.size()));
    g_key_file_set_boolean(file, list, "saved", TRUE);
    for (size_t i = 0; i < servers.size(); ++i) {
        const std::string group = std::string(list) + "-" + std::to_string(i);
        const auto& s = servers[i];
        g_key_file_set_string(file, group.c_str(), "network", s.network.c_str());
        g_key_file_set_string(file, group.c_str(), "host", s.host.c_str());
        g_key_file_set_integer(file, group.c_str(), "port", s.port);
        g_key_file_set_boolean(file, group.c_str(), "tls", s.tls);
        g_key_file_set_string(file, group.c_str(), "channel", s.channel.c_str());
        g_key_file_set_boolean(file, group.c_str(), "insecure", s.insecure);
        g_key_file_set_string(file, group.c_str(), "account", s.account.c_str());  // never the password
        g_key_file_set_string(file, group.c_str(), "mechanism", s.mechanism.c_str());
        g_key_file_set_string(file, group.c_str(), "certificate", s.certificate.c_str());  // the path, never the key
        g_key_file_set_string(file, group.c_str(), "pin", s.pin.c_str());
    }
    saveConfig(file);
    g_key_file_free(file);
}

// ---------------------------------------------------------------- pictures
GdkTexture* textureOf(const Image& image) {
    if (image.empty()) return nullptr;
    GBytes* bytes = g_bytes_new(image.pixels.data(), image.pixels.size() * 4);
    // Premultiplied native-endian ARGB32, as Cairo uses.
    GdkTexture* texture = gdk_memory_texture_new(image.width, image.height, GDK_MEMORY_DEFAULT, bytes, size_t(image.width) * 4);
    g_bytes_unref(bytes);
    return texture;
}
GtkWidget* glyphImage(ComicEngine& engine, const char* glyph, int size) {
    GtkWidget* picture = gtk_image_new();
    if (GdkTexture* texture = textureOf(engine.icon(glyph, size, 2))) {
        gtk_image_set_from_paintable(GTK_IMAGE(picture), GDK_PAINTABLE(texture));
        g_object_unref(texture);
    }
    gtk_image_set_pixel_size(GTK_IMAGE(picture), size);
    return picture;
}

std::vector<std::string> trustRoots() {
    if (const char* custom = std::getenv("COMIC_CHAT_CA_FILE")) return readPemBundle(custom);
    for (const char* path : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                             "/etc/ssl/cert.pem", "/usr/local/share/certs/ca-root-nss.crt"})
        if (g_file_test(path, G_FILE_TEST_EXISTS)) return readPemBundle(path);
    return {};
}

void applyTheme(const std::string& theme) {
    GtkSettings* settings = gtk_settings_get_default();
    if (theme == "dark") g_object_set(settings, "gtk-application-prefer-dark-theme", TRUE, nullptr);
    else if (theme == "light") g_object_set(settings, "gtk-application-prefer-dark-theme", FALSE, nullptr);
    else gtk_settings_reset_property(settings, "gtk-application-prefer-dark-theme");
}
bool darkTheme() {
    gboolean dark = FALSE;
    gchar* name = nullptr;
    g_object_get(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", &dark, "gtk-theme-name", &name, nullptr);
    const bool themed = name && g_strrstr(name, "-dark");
    g_free(name);
    return dark || themed;
}

// ---------------------------------------------------------------- text windows
// A text window's buffer in the chosen text theme (text_themes.h): the time,
// the nick and the message in columns, wrapped under the message, or the
// classic "[12:34] <@nick> text". Each line carries both forms: what is
// tagged "c" shows only in the classic theme, "m" only in the others, so a
// new theme restyles what is already there. Every buffer shares one tag table.
const TextTheme& currentTextTheme() { return textTheme(configString("view", "text-theme", "auto"), darkTheme()); }
std::string hexColour(unsigned c) {
    char out[8];
    std::snprintf(out, sizeof out, "#%06x", c);
    return out;
}
GtkTextTagTable* textTags() {
    static GtkTextTagTable* table = nullptr;
    if (table) return table;
    table = gtk_text_tag_table_new();
    auto add = [&](const std::string& name) {
        GtkTextTag* tag = gtk_text_tag_new(name.c_str());
        gtk_text_tag_table_add(table, tag);
        g_object_unref(tag);
        return tag;
    };
    for (const char* name : {"time", "info", "event", "quit", "notice", "alert", "own", "action", "mention", "name",
                             "muted", "join", "leave", "accent", "mention-back", "who", "c", "m"}) add(name);
    for (int i = 0; i < 10; ++i) add("n" + std::to_string(i));
    g_object_set(add("bold"), "weight", PANGO_WEIGHT_BOLD, nullptr);
    g_object_set(add("italic"), "style", PANGO_STYLE_ITALIC, nullptr);
    g_object_set(add("underline"), "underline", PANGO_UNDERLINE_SINGLE, nullptr);
    g_object_set(add("strike"), "strikethrough", TRUE, nullptr);
    static const char* palette[16] = {"#ffffff", "#000000", "#00007f", "#009300", "#ff0000", "#7f0000", "#9c009c", "#fc7f00",
                                      "#ffff00", "#00fc00", "#009393", "#00ffff", "#0000fc", "#ff00ff", "#7f7f7f", "#d2d2d2"};
    for (int i = 0; i < 16; ++i) g_object_set(add("fg" + std::to_string(i)), "foreground", palette[i], nullptr);
    for (int i = 0; i < 16; ++i) g_object_set(add("bg" + std::to_string(i)), "background", palette[i], nullptr);
    return table;
}
void colourText() {
    const TextTheme& t = currentTextTheme();
    auto tag = [&](const std::string& name) { return gtk_text_tag_table_lookup(textTags(), name.c_str()); };
    auto set = [&](const std::string& name, unsigned colour) {
        g_object_set(tag(name), "foreground", hexColour(colour).c_str(), nullptr);
    };
    set("time", t.muted);
    set("muted", t.muted);
    set("info", t.classic ? t.accent : t.event);
    set("event", t.event);
    set("quit", t.classic ? t.leave : t.event);
    set("notice", t.notice);
    set("alert", t.alert);
    set("own", t.muted);
    set("action", t.action);
    set("mention", t.mention);
    set("join", t.join);
    set("leave", t.leave);
    set("accent", t.accent);
    if (t.classic) g_object_set(tag("mention-back"), "background-set", FALSE, nullptr);
    else g_object_set(tag("mention-back"), "background", hexColour(t.mentionBack).c_str(), nullptr);
    for (int i = 0; i < 10; ++i) {
        if (t.classic) g_object_set(tag("n" + std::to_string(i)), "foreground-set", FALSE, "weight-set", FALSE, nullptr);
        else g_object_set(tag("n" + std::to_string(i)), "foreground", hexColour(t.nicks[i]).c_str(),
                          "weight", PANGO_WEIGHT_SEMIBOLD, nullptr);
    }
    g_object_set(tag("who"), "weight", t.classic ? PANGO_WEIGHT_NORMAL : PANGO_WEIGHT_SEMIBOLD, nullptr);
    g_object_set(tag("c"), "invisible", !t.classic, nullptr);
    g_object_set(tag("m"), "invisible", t.classic, nullptr);
}
// The text columns, in characters: the time, then the nick set against the
// column's right edge, then the message, which wraps under itself.
constexpr int kNickWidth = 14, kNickEnd = 21, kTextStart = 23;
// The window furniture of a text window, which the theme decides.
void styleTextWindow(GtkWidget* view) {
    const TextTheme& t = currentTextTheme();
    GtkTextView* text = GTK_TEXT_VIEW(view);
    gtk_text_view_set_monospace(text, TRUE);
    gtk_text_view_set_left_margin(text, t.classic ? 6 : 10);
    gtk_text_view_set_right_margin(text, t.classic ? 6 : 10);
    gtk_text_view_set_top_margin(text, t.classic ? 2 : 6);
    gtk_text_view_set_bottom_margin(text, t.classic ? 2 : 6);
    gtk_text_view_set_pixels_below_lines(text, t.classic ? 0 : 3);
    gtk_text_view_set_pixels_inside_wrap(text, t.classic ? 0 : 2);
    // The width of a hundred characters of the text windows' font.
    PangoLayout* sample = gtk_widget_create_pango_layout(view, std::string(100, '0').c_str());
    PangoFontDescription* mono = pango_font_description_from_string("monospace 10.5");
    pango_layout_set_font_description(sample, mono);
    int hundred = 0;
    pango_layout_get_size(sample, &hundred, nullptr);
    pango_font_description_free(mono);
    g_object_unref(sample);
    const double cell = double(hundred) / PANGO_SCALE / 100;
    // Classic wraps under the line, past the "[12:34] ".
    gtk_text_view_set_indent(text, -int(cell * (t.classic ? 8 : kTextStart) + 0.5));
    PangoTabArray* columns = pango_tab_array_new(t.classic ? 0 : 2, TRUE);
    if (!t.classic) {
        pango_tab_array_set_tab(columns, 0, PANGO_TAB_RIGHT, int(cell * kNickEnd + 0.5));
        pango_tab_array_set_tab(columns, 1, PANGO_TAB_LEFT, int(cell * kTextStart + 0.5));
    }
    gtk_text_view_set_tabs(text, columns);
    pango_tab_array_free(columns);
}
// One set of colours for the whole window, from the theme: menu bar, toolbar,
// tabs, topic, panels, input and status bar, in either view.
void loadTextCss() {
    static GtkCssProvider* css = nullptr;
    if (!css) {
        css = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }
    const TextTheme& t = currentTextTheme();
    std::string sheet = R"(
textview.cc-chat, textview.cc-chat > text { background-color: @back; color: @text; }
textview.cc-chat { font-size: 10.5pt; }
window.cc-app, window.cc-app menubar, window.cc-app .toolbar, window.cc-app .statusbar,
window.cc-app notebook, window.cc-app notebook > header, window.cc-app notebook > stack,
window.cc-app .cc-room, window.cc-app .cc-compose, window.cc-app .cc-members,
window.cc-app .cc-members scrolledwindow, window.cc-app .cc-members viewport, window.cc-app .cc-members flowbox {
  background-color: @panel; background-image: none; color: @text; box-shadow: none; }
window.cc-app menubar { border-bottom: 1px solid @line; }
window.cc-app .toolbar { border-bottom: 1px solid @line; }
window.cc-app .toolbar button:hover, window.cc-app .toolbar button:checked { background-color: alpha(@accent, 0.18); }
window.cc-app notebook { border: none; }
window.cc-app notebook > header { border: none; border-bottom: 1px solid @line; }
window.cc-app notebook > header tab { background: none; color: @muted; border: none; box-shadow: none; padding: 5px 12px; }
window.cc-app notebook > header tab label { color: @muted; }
window.cc-app notebook > header tab:checked { box-shadow: inset 0 -2px @accent; }
window.cc-app notebook > header tab:checked label { color: @text; }
window.cc-app notebook > header tab:hover { background-color: alpha(@accent, 0.12); }
window.cc-app #topic-strip { color: @text; font-weight: 600; padding: 0 6px; }
window.cc-app #topic-by { color: @muted; padding: 0 6px; }
window.cc-app .cc-compose { border-top: 1px solid @line; padding: 7px 8px; }
window.cc-app .cc-compose entry { background-color: @back; color: @text; border: 1px solid @line; border-radius: 8px;
  min-height: 28px; }
window.cc-app .cc-compose entry:focus-within { border-color: @accent; }
window.cc-app .cc-compose button { min-width: 28px; min-height: 28px; padding: 0; background: none; border: none; box-shadow: none; }
window.cc-app .cc-compose button:hover { background-color: alpha(@accent, 0.18); }
window.cc-app .cc-compose button.suggested-action { min-width: 76px; background-color: @accent; color: @onaccent; }
window.cc-app .cc-compose button.suggested-action label { color: @onaccent; font-weight: 600; }
window.cc-app .cc-compose separator { background-color: @line; min-width: 1px; margin: 4px 5px; }
window.cc-app .cc-compose > label { color: @muted; font-weight: 600; }
window.cc-app .cc-members { border-left: 1px solid @line; }
window.cc-app .cc-members flowboxchild:selected { background-color: alpha(@accent, 0.22); color: @text; }
window.cc-app .statusbar { border-top: 1px solid @line; color: @muted; }
window.cc-app .statusbar label { color: @muted; }
window.cc-app paned > separator, window.cc-app paned > separator.wide, window.cc-app paned.vertical > separator.wide {
  padding: 0; margin: 0;
  background-color: @line; background-image: none; border: none; box-shadow: none; min-width: 1px; min-height: 1px; }
/* Dialogs and menus are the same surface as the chat window. */
window { background-color: @panel; color: @text; }
popover > contents, popover > arrow { background-color: @panel; color: @text; border: 1px solid @line; }
popover modelbutton:hover { background-color: alpha(@accent, 0.18); }
tooltip { background-color: @panel; color: @text; border: 1px solid @line; }
window entry, window spinbutton, window dropdown > button, window list, window listview, window columnview {
  background-color: @back; color: @text; background-image: none; }
window entry, window spinbutton, window dropdown > button { border: 1px solid @line; border-radius: 8px; box-shadow: none; }
window entry:focus-within, window spinbutton:focus-within { border-color: @accent; }
window spinbutton entry { border: none; }
window button { border-radius: 8px; }
window button.suggested-action { background-color: @accent; background-image: none; color: @onaccent; border-color: @accent; }
window list row:selected, window listview row:selected, window columnview row:selected {
  background-color: alpha(@accent, 0.25); color: @text; }
)";
    const std::pair<const char*, unsigned> names[] = {{"@back", t.background}, {"@panel", t.panel}, {"@text", t.text},
                                                      {"@line", t.line}, {"@muted", t.muted}, {"@accent", t.accent},
                                                      {"@onaccent", t.dark ? t.background : 0xffffffu}};
    for (const auto& [name, colour] : names)
        for (size_t at = sheet.find(name); at != std::string::npos; at = sheet.find(name, at))
            sheet.replace(at, std::strlen(name), hexColour(colour));
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(css, sheet.c_str());
#else
    gtk_css_provider_load_from_data(css, sheet.c_str(), -1);
#endif
}
GtkTextBuffer* newTextBuffer() { return gtk_text_buffer_new(textTags()); }
GtkWidget* newTextWindow() {
    GtkTextBuffer* buffer = newTextBuffer();
    GtkWidget* view = gtk_text_view_new_with_buffer(buffer);
    g_object_unref(buffer);
    gtk_widget_add_css_class(view, "cc-chat");
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    styleTextWindow(view);
    // A window that gets lines while hidden opens at its newest one.
    g_signal_connect(view, "map", G_CALLBACK(+[](GtkWidget* widget, gpointer) {
        g_idle_add_full(G_PRIORITY_LOW, +[](gpointer data) -> gboolean {
            if (GtkAdjustment* a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(data)))
                gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a));
            return G_SOURCE_REMOVE;
        }, g_object_ref(widget), g_object_unref);
    }), nullptr);
    return view;
}
// "12:34"
std::string clockNow(GDateTime* when = nullptr) {
    GDateTime* now = when ? g_date_time_ref(when) : g_date_time_new_now_local();
    gchar* text = g_date_time_format(now, "%H:%M");
    std::string out = text;
    g_free(text);
    g_date_time_unref(now);
    return out;
}
// text with its IRC formatting codes, in the colour of the tag named base.
void insertText(GtkTextBuffer* buffer, GtkTextIter* at, const std::string& text, const char* base) {
    bool bold = false, italic = false, underline = false, strike = false;
    int fore = -1, back = -1;
    std::string run;
    auto flush = [&] {
        if (run.empty()) return;
        const int from = gtk_text_iter_get_offset(at);
        if (!g_utf8_validate(run.c_str(), gssize(run.size()), nullptr)) {
            gchar* valid = g_utf8_make_valid(run.c_str(), gssize(run.size()));
            run = valid;
            g_free(valid);
        }
        gtk_text_buffer_insert(buffer, at, run.c_str(), int(run.size()));
        run.clear();
        GtkTextIter start;
        gtk_text_buffer_get_iter_at_offset(buffer, &start, from);
        auto tag = [&](const std::string& name) { gtk_text_buffer_apply_tag_by_name(buffer, name.c_str(), &start, at); };
        if (base) tag(base);
        if (bold) tag("bold");
        if (italic) tag("italic");
        if (underline) tag("underline");
        if (strike) tag("strike");
        if (fore >= 0 && fore < 16) tag("fg" + std::to_string(fore));
        if (back >= 0 && back < 16) tag("bg" + std::to_string(back));
    };
    const size_t n = text.size();
    auto digit = [&](size_t i) { return i < n && text[i] >= '0' && text[i] <= '9'; };
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '\n' || c == '\t' || c == '\r') { run += ' '; continue; }
        if (c >= 0x20) { run += char(c); continue; }
        flush();
        if (c == 0x02) bold = !bold;
        else if (c == 0x1d) italic = !italic;
        else if (c == 0x1f) underline = !underline;
        else if (c == 0x1e) strike = !strike;
        else if (c == 0x0f) { bold = italic = underline = strike = false; fore = back = -1; }
        else if (c == 0x03) {
            auto number = [&](int* out) {
                if (!digit(i + 1)) return false;
                int value = text[++i] - '0';
                if (digit(i + 1)) value = value * 10 + (text[++i] - '0');
                *out = value;
                return true;
            };
            int value = -1;
            if (!number(&value)) { fore = back = -1; continue; }
            fore = value;
            if (i + 1 < n && text[i + 1] == ',' && digit(i + 2)) {
                ++i;
                number(&value);
                back = value;
            }
        }
    }
    flush();
}
void insertTagged(GtkTextBuffer* buffer, GtkTextIter* at, const std::string& text, const char* tag) {
    if (text.empty()) return;
    if (tag) gtk_text_buffer_insert_with_tags_by_name(buffer, at, text.c_str(), -1, tag, nullptr);
    else gtk_text_buffer_insert(buffer, at, text.c_str(), -1);
}
// "<@nick> " with the name marked, for its menu and double-click.
void insertName(GtkTextBuffer* buffer, GtkTextIter* at, const std::string& open, const std::string& nick,
                const std::string& close, const char* base) {
    insertTagged(buffer, at, open, base);
    const int name = gtk_text_iter_get_offset(at);
    insertTagged(buffer, at, nick, base);
    GtkTextIter start, end = *at;
    gtk_text_buffer_get_iter_at_offset(buffer, &start, name);
    gtk_text_buffer_apply_tag_by_name(buffer, "name", &start, &end);
    insertTagged(buffer, at, close, base);
}
void insertTime(GtkTextBuffer* buffer, GtkTextIter* at, const std::string& time) {
    insertTagged(buffer, at, "[", "c");
    insertTagged(buffer, at, time, "time");
    insertTagged(buffer, at, "] ", "c");
}
void tagFrom(GtkTextBuffer* buffer, int from, GtkTextIter* to, const char* tag) {
    GtkTextIter start;
    gtk_text_buffer_get_iter_at_offset(buffer, &start, from);
    gtk_text_buffer_apply_tag_by_name(buffer, tag, &start, to);
}
// How many characters text takes, and its first count of them.
size_t characters(const std::string& text) { return size_t(g_utf8_strlen(text.c_str(), gssize(text.size()))); }
std::string firstCharacters(const std::string& text, size_t count) {
    const char* end = g_utf8_offset_to_pointer(text.c_str(), glong(count));
    return std::string(text.c_str(), end);
}
// A nick cut to fit its column: the rest of it stays in the buffer for the
// classic theme, and for the name's menu.
void insertColumnName(GtkTextBuffer* buffer, GtkTextIter* at, const std::string& nick, size_t room, const char* base) {
    const int name = gtk_text_iter_get_offset(at);
    if (g_utf8_validate(nick.c_str(), gssize(nick.size()), nullptr) && characters(nick) > room) {
        const std::string shown = firstCharacters(nick, room - 1);
        insertTagged(buffer, at, shown, base);
        const int cut = gtk_text_iter_get_offset(at);
        insertTagged(buffer, at, "…", base);
        tagFrom(buffer, cut, at, "m");
        const int rest = gtk_text_iter_get_offset(at);
        insertTagged(buffer, at, nick.substr(shown.size()), base);
        tagFrom(buffer, rest, at, "c");
    } else {
        insertTagged(buffer, at, nick, base);
    }
    tagFrom(buffer, name, at, "name");
}
// A person's line at *at. rank is their status mark; text has its formatting codes.
void insertChat(GtkTextBuffer* buffer, GtkTextIter* at, const std::string& time, const std::string& rank,
                const std::string& nick, const std::string& text, bool action, bool mention,
                const std::string& quote = {}) {
    insertTime(buffer, at, time);
    const char* colour = action ? "action" : mention ? "mention" : nullptr;
    const std::string shade = "n" + std::to_string(nickIndex(nick));
    auto name = [&](size_t room) {
        const int from = gtk_text_iter_get_offset(at);
        insertColumnName(buffer, at, nick, room, colour);
        tagFrom(buffer, from, at, mention ? "who" : shade.c_str());
    };
    insertTagged(buffer, at, "\t", "m");
    if (action) {
        insertTagged(buffer, at, "*", "action");
        insertTagged(buffer, at, "\t", "m");
        insertTagged(buffer, at, " ", "c");
        name(1000);
        insertTagged(buffer, at, " ", colour);
    } else {
        insertTagged(buffer, at, "<", "c");
        insertTagged(buffer, at, rank, "muted");
        name(size_t(kNickWidth) - rank.size());
        insertTagged(buffer, at, "> ", "c");
        insertTagged(buffer, at, "\t", "m");
    }
    if (!quote.empty()) insertTagged(buffer, at, "↪ " + quote + " · ", "muted");
    const int said = gtk_text_iter_get_offset(at);
    insertText(buffer, at, text, colour);
    if (mention) tagFrom(buffer, said, at, "mention-back");
}
// The person's name under (x, y) in a text window, or empty.
std::string nameAt(GtkWidget* view, double x, double y) {
    int bx = 0, by = 0;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(view), GTK_TEXT_WINDOW_WIDGET, int(x), int(y), &bx, &by);
    GtkTextIter at;
    GtkTextTag* tag = gtk_text_tag_table_lookup(textTags(), "name");
    if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(view), &at, bx, by) || !gtk_text_iter_has_tag(&at, tag)) return {};
    GtkTextIter start = at, end = at;
    if (!gtk_text_iter_starts_tag(&start, tag)) gtk_text_iter_backward_to_tag_toggle(&start, tag);
    gtk_text_iter_forward_to_tag_toggle(&end, tag);
    gchar* text = gtk_text_iter_get_text(&start, &end);
    std::string out = text ? text : "";
    g_free(text);
    if (const auto cut = out.find("…"); cut != std::string::npos) out.erase(cut, std::strlen("…"));
    return out;
}
void scrollToEnd(GtkWidget* view) {
    GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    GtkTextMark* mark = gtk_text_buffer_create_mark(buffer, nullptr, &end, FALSE);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(view), mark);
    gtk_text_buffer_delete_mark(buffer, mark);
}

class ChatWindow;
GtkWidget* modalWindow(GtkWidget* parent, const char* title, int width, int height);
GtkWidget* paddedBox(GtkWidget* dialog);
GtkWidget* leftLabel(const char* text);
GMenu* g_scriptCommands = nullptr;  // Tools > Script Commands in the menu bar
std::vector<ChatWindow*> g_windows;

// ---------------------------------------------------------------- window
class ChatWindow {
public:
    explicit ChatWindow(GtkApplication* app) : app(app) {
        g_windows.push_back(this);
        // The room tab before you join anywhere; later rooms get their own.
        rooms.push_back(std::make_unique<Room>());
        rooms[0]->engine = std::make_unique<ComicEngine>(g_argv0);
        engine = rooms[0]->engine.get();
        window = gtk_application_window_new(app);
        gtk_application_window_set_show_menubar(GTK_APPLICATION_WINDOW(window), TRUE);
        gtk_window_set_title(GTK_WINDOW(window), "Comic Chat");
        gtk_window_set_default_size(GTK_WINDOW(window), 1180, 790);  // as the Qt and Mac clients
        g_object_set_data(G_OBJECT(window), "chat", this);
        g_signal_connect(window, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer self) {
            delete static_cast<ChatWindow*>(self);
        }), this);
        addActions();
        engine->setBubbleStyle(std::atoi(configString("view", "bubbles", "0").c_str()));
        applyNames(*engine);
        loadFlood();
        panelSize = std::atoi(configString("view", "panel-size", "1").c_str());
        panelColumns = std::atoi(configString("view", "panel-columns", "0").c_str());
        darkPage = darkTheme();
        colourText();
        engine->setPanelSize(panelSize);
        engine->setPanelColumns(panelColumns);
        engine->setDark(darkPage, currentTextTheme().background);

        GtkWidget* outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_window_set_child(GTK_WINDOW(window), outer);
        gtk_box_append(GTK_BOX(outer), makeToolbar());

        split = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_vexpand(split, TRUE);
        gtk_box_append(GTK_BOX(outer), split);
        gtk_paned_set_start_child(GTK_PANED(split), makeConversation());
        memberPane = makeMemberPane();
        gtk_paned_set_end_child(GTK_PANED(split), memberPane);
        gtk_paned_set_resize_end_child(GTK_PANED(split), FALSE);
        gtk_paned_set_shrink_end_child(GTK_PANED(split), FALSE);
        gtk_paned_set_position(GTK_PANED(split), 860);

        GtkWidget* status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_add_css_class(status, "statusbar");
        statusLabel = gtk_label_new("Disconnected · choose Connect to pick a server");
        gtk_label_set_xalign(GTK_LABEL(statusLabel), 0);
        gtk_label_set_ellipsize(GTK_LABEL(statusLabel), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(statusLabel, TRUE);
        tlsLabel = gtk_label_new("");
        membersLabel = gtk_label_new("");
        lagLabel = gtk_label_new("");
        gtk_box_append(GTK_BOX(status), statusLabel);
        gtk_box_append(GTK_BOX(status), lagLabel);
        gtk_box_append(GTK_BOX(status), tlsLabel);
        gtk_box_append(GTK_BOX(status), membersLabel);
        gtk_box_append(GTK_BOX(outer), status);
        statusBox = status;
        gtk_widget_set_visible(memberPane, configString("view", "member-list", "1") != "0");
        gtk_widget_set_visible(statusBox, configString("view", "status-bar", "1") != "0");
        textMode = configString("view", "text-mode", "0") == "1";
        for (auto& room : rooms) gtk_stack_set_visible_child_name(GTK_STACK(room->stack), textMode ? "text" : "comic");
        applyTextTheme();

        appendStatus("Disconnected · choose Connect to pick a server");
        refreshMembers();
        updateTitle();
        startScripts();
        tick = g_timeout_add(40, +[](gpointer self) -> gboolean {
            static_cast<ChatWindow*>(self)->idle();
            return G_SOURCE_CONTINUE;
        }, this);
        gtk_window_present(GTK_WINDOW(window));
    }
    ~ChatWindow() {
        g_source_remove(tick);
        if (statusResetSource) { g_source_remove(statusResetSource); statusResetSource = 0; }
        // The widgets outlive this object while the window is torn down.
        g_signal_handlers_disconnect_by_data(tabs, this);
        for (auto& room : rooms) forgetRoomWidgets(*room);
        if (scripts) scripts->stop();
        tlsLabel = nullptr;
        userClosed = true;
        cancelReconnect();
        endCall();
        *alive = false;
        for (auto& query : queries) g_signal_handlers_disconnect_by_data(query->close, this);
        closeConnection();
        secure.reset();  // before the session its callbacks use
        std::erase(g_windows, this);
    }

    GtkWidget* window = nullptr;
    void showConnectDialog(std::optional<SavedServer> preset = std::nullopt);
    void showFloodDialog();
    void showScriptsDialog();
    void showProfileDialog();
    // Room > Send Backdrop to Room: the original's operator backdrop sync.
    void syncBackdrop() {
        if (!session || session->channel().empty()) { appendStatus("Join a room first"); return; }
        const std::string title = comic_data::backdrop_title(engine->backdrop());
        if (session->syncBackdrop(engine->backdrop())) appendRoom("You gave " + session->channel() + " the backdrop " + title);
        else appendRoom("Only room operators can set the room's backdrop");
    }
    // Member > Get Profile.
    void requestProfile(const std::string& nick) {
        if (!session) return;
        const bool own = !session->nick().empty() && g_ascii_strcasecmp(nick.c_str(), session->nick().c_str()) == 0;
        if (!session->requestProfile(nick)) appendRoom("Still waiting for " + nick + "'s profile");
        else if (!own) appendStatus("Asked " + nick + " for their profile. Only Comic Chat users answer.");
    }
    // A line in the room's transcript, or the status tab outside a room.
    void appendRoom(const std::string& text) {
        append(frontText(), text);
        gtk_label_set_text(GTK_LABEL(statusLabel), text.c_str());
    }
    void setActionEnabled(const char* name, bool enabled) {
        if (GAction* action = g_action_map_lookup_action(G_ACTION_MAP(window), name))
            g_simple_action_set_enabled(G_SIMPLE_ACTION(action), enabled);
    }
    // again: making a dropped connection again, to the rooms it was in.
    void connectTo(const SavedServer& server, const std::string& nick, std::string password = {}, bool again = false);
    void quitServer() {
        userClosed = true;
        cancelReconnect();
        if (session) session->quit();
    }

    // --- asking for a line (a two-factor code, a password). done gets the
    // text, or nothing when the question was cancelled or closed; it is not
    // called once this window is gone.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    void askText(const std::string& title, const std::string& prompt, bool secret,
                 std::function<void(std::optional<std::string>)> done) {
        struct Ask {
            std::function<void(std::optional<std::string>)> done;
            std::weak_ptr<bool> alive;
            GtkWidget* entry = nullptr;
        };
        auto* ask = new Ask{std::move(done), alive};
        GtkWidget* dialog = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(dialog), title.c_str());
        gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
        gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
        gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);
        gtk_window_set_default_size(GTK_WINDOW(dialog), 380, -1);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        for (auto margin : {&gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom, &gtk_widget_set_margin_start, &gtk_widget_set_margin_end})
            margin(box, 16);
        GtkWidget* label = gtk_label_new(prompt.c_str());
        gtk_label_set_wrap(GTK_LABEL(label), TRUE);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_box_append(GTK_BOX(box), label);
        ask->entry = secret ? gtk_password_entry_new() : gtk_entry_new();
        if (!secret) gtk_entry_set_input_purpose(GTK_ENTRY(ask->entry), GTK_INPUT_PURPOSE_DIGITS);
        gtk_accessible_update_property(GTK_ACCESSIBLE(ask->entry), GTK_ACCESSIBLE_PROPERTY_LABEL, prompt.c_str(), -1);
        gtk_box_append(GTK_BOX(box), ask->entry);
        GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(buttons, GTK_ALIGN_END);
        GtkWidget* cancel = gtk_button_new_with_mnemonic("_Cancel");
        GtkWidget* ok = gtk_button_new_with_mnemonic("_OK");
        gtk_widget_add_css_class(ok, "suggested-action");
        gtk_box_append(GTK_BOX(buttons), cancel);
        gtk_box_append(GTK_BOX(buttons), ok);
        gtk_box_append(GTK_BOX(box), buttons);
        gtk_window_set_child(GTK_WINDOW(dialog), box);
        // Closing or cancelling answers with nothing.
        g_object_set_data_full(G_OBJECT(dialog), "ask", ask, +[](gpointer data) {
            auto* a = static_cast<Ask*>(data);
            auto done = std::move(a->done);
            const bool live = !a->alive.expired();
            delete a;
            if (done && live) done(std::nullopt);
        });
        auto answer = +[](GtkWidget*, gpointer d) {
            auto* a = static_cast<Ask*>(g_object_get_data(G_OBJECT(d), "ask"));
            if (!a || !a->done) return;
            std::string text = gtk_editable_get_text(GTK_EDITABLE(a->entry));
            gtk_editable_set_text(GTK_EDITABLE(a->entry), "");
            auto done = std::move(a->done);
            a->done = nullptr;
            const bool live = !a->alive.expired();
            gtk_window_destroy(GTK_WINDOW(d));
            if (live) done(text);
            std::fill(text.begin(), text.end(), '\0');
        };
        g_signal_connect(ok, "clicked", G_CALLBACK(answer), dialog);
        g_signal_connect(ask->entry, "activate", G_CALLBACK(answer), dialog);
        g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), dialog);
        gtk_window_present(GTK_WINDOW(dialog));
        gtk_widget_grab_focus(ask->entry);
    }

    // --- making a dropped connection again: after 2, 4, 8 … up to 120
    // seconds, to the rooms it was in. Leaving on purpose stops it.
    unsigned connectionId = 0;
    guint reconnectTimer = 0;
    int reconnectAttempt = 0;
    bool userClosed = false;
    std::vector<std::string> reconnectRooms;
    std::string reconnectNick, peerAddress;
    void cancelReconnect() {
        if (reconnectTimer) g_source_remove(reconnectTimer);
        reconnectTimer = 0;
    }
    void connectionEnded(const std::vector<std::string>& rooms, bool live) {
        if (userClosed || (!live && reconnectAttempt == 0)) return;
        scheduleReconnect(rooms.empty() ? reconnectRooms : rooms);
    }
    void scheduleReconnect(std::vector<std::string> rooms) {
        if (userClosed || reconnectTimer || server.host.empty()) return;
        reconnectRooms = std::move(rooms);
        const int delay = std::min(120, 2 << std::min(reconnectAttempt, 6));
        ++reconnectAttempt;
        appendStatus("Connection lost; connecting again in " + std::to_string(delay) +
                     " seconds (File › Disconnect stops this)");
        reconnectTimer = g_timeout_add_seconds(guint(delay), +[](gpointer self) -> gboolean {
            auto* w = static_cast<ChatWindow*>(self);
            w->reconnectTimer = 0;
            w->reconnect();
            return G_SOURCE_REMOVE;
        }, this);
    }
    void reconnect() {
        if (userClosed) return;
        if (server.account.empty() || server.mechanism == "EXTERNAL") { connectTo(server, reconnectNick, {}, true); return; }
        // The password is never kept: ask for it again.
        askText("Sign In Again", "The connection to " + server.host + " was lost. Enter the password for " +
                server.account + " to connect again.", true, [this](std::optional<std::string> password) {
            if (userClosed || reconnectTimer) return;
            if (!password || password->empty()) {
                reconnectAttempt = 0;
                appendStatus("Not connecting again");
                return;
            }
            connectTo(server, reconnectNick, std::move(*password), true);
        });
    }

    // --- room calls (Onyx): the Qt client's call engine in a window of ours.
    struct CallUi {
        GtkWidget *window = nullptr, *status = nullptr, *picture = nullptr;
        GtkWidget *voice = nullptr, *video = nullptr, *leave = nullptr;
        GtkWidget *microphone = nullptr, *speaker = nullptr, *camera = nullptr;
        std::vector<std::string> microphones, speakers, cameras;  // ids; the first is the default
    };
    std::unique_ptr<RoomCall> call;
    CallUi callUi;
    guint callPump = 0;
    bool callAllowed() const {
        return call && session && session->canCall() &&
               g_ascii_strcasecmp(session->channel().c_str(), call->room().c_str()) == 0;
    }
    void endCall(const std::string& reason = {}) {
        if (!call && !callUi.window) return;
        if (callPump) { g_source_remove(callPump); callPump = 0; }
        auto old = std::move(call);
        if (old) old->leave();
        old.reset();
        if (GtkWidget* w = std::exchange(callUi.window, nullptr)) gtk_window_destroy(GTK_WINDOW(w));
        callUi = {};
        if (!reason.empty()) appendStatus(reason);
    }
    void setCallBusy(bool busy) {
        if (!callUi.window) return;
        const bool may = !busy && callAllowed();
        gtk_widget_set_sensitive(callUi.voice, may);
        gtk_widget_set_sensitive(callUi.video, may);
        gtk_widget_set_sensitive(callUi.leave, busy);
        for (GtkWidget* pick : {callUi.microphone, callUi.speaker, callUi.camera}) gtk_widget_set_sensitive(pick, !busy);
    }
    static GtkWidget* devicePicker(const char* none, const std::vector<CallDevice>& devices, std::vector<std::string>& ids) {
        GtkStringList* names = gtk_string_list_new(nullptr);
        gtk_string_list_append(names, none);
        ids.assign(1, std::string());
        for (const auto& device : devices) {
            gtk_string_list_append(names, device.name.c_str());
            ids.push_back(device.id);
        }
        GtkWidget* pick = gtk_drop_down_new(G_LIST_MODEL(names), nullptr);
        gtk_accessible_update_property(GTK_ACCESSIBLE(pick), GTK_ACCESSIBLE_PROPERTY_LABEL, none, -1);
        return pick;
    }
    static std::string picked(GtkWidget* pick, const std::vector<std::string>& ids) {
        const guint at = gtk_drop_down_get_selected(GTK_DROP_DOWN(pick));
        return at < ids.size() ? ids[at] : std::string();
    }
    void showCallWindow() {
        if (callUi.window) { gtk_window_present(GTK_WINDOW(callUi.window)); return; }
        if (!RoomCall::available()) { appendStatus("This build has no call support (Qt Multimedia was not found)"); return; }
        if (!session || !session->canCall()) {
            appendStatus("Calls need a joined Onyx room, over TLS with a verified certificate, whose policy allows plain media");
            return;
        }
        const std::string room = session->channel();
        const unsigned id = connectionId;
        RoomCall::Events ev;
        ev.send = [this, id](const std::string& line) {
            if (!session || id != connectionId || !session->registered()) return false;
            session->raw(line);
            return true;
        };
        ev.allowed = [this, id] { return id == connectionId && callAllowed(); };
        ev.status = [this](const std::string& text) {
            if (callUi.status) gtk_label_set_text(GTK_LABEL(callUi.status), text.c_str());
        };
        ev.busy = [this](bool busy) { setCallBusy(busy); };
        ev.picture = [this](const Image& image) {
            if (!callUi.picture) return;
            GdkTexture* texture = textureOf(image);
            gtk_picture_set_paintable(GTK_PICTURE(callUi.picture), texture ? GDK_PAINTABLE(texture) : nullptr);
            if (texture) g_object_unref(texture);
        };
        call = std::make_unique<RoomCall>(room, session->nick(), session->serverName(), server.host, peerAddress, std::move(ev));
        CallUi& ui = callUi;
        ui.window = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(ui.window), ("Room Call · " + room).c_str());
        gtk_window_set_transient_for(GTK_WINDOW(ui.window), GTK_WINDOW(window));
        gtk_window_set_destroy_with_parent(GTK_WINDOW(ui.window), TRUE);
        gtk_window_set_default_size(GTK_WINDOW(ui.window), 360, -1);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        for (auto margin : {&gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom, &gtk_widget_set_margin_start, &gtk_widget_set_margin_end})
            margin(box, 14);
        ui.status = gtk_label_new(("Join the native call in " + room).c_str());
        gtk_label_set_xalign(GTK_LABEL(ui.status), 0);
        gtk_label_set_wrap(GTK_LABEL(ui.status), TRUE);
        gtk_box_append(GTK_BOX(box), ui.status);
        GtkWidget* privacy = gtk_label_new("Native UDP calls send audio and video unencrypted. Other people on the network can receive them.");
        gtk_label_set_wrap(GTK_LABEL(privacy), TRUE);
        gtk_label_set_xalign(GTK_LABEL(privacy), 0);
        gtk_widget_add_css_class(privacy, "dim-label");
        gtk_box_append(GTK_BOX(box), privacy);
        ui.picture = gtk_picture_new();
        gtk_widget_set_size_request(ui.picture, 320, 240);
        gtk_box_append(GTK_BOX(box), ui.picture);
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
        ui.microphone = devicePicker("System default microphone", RoomCall::microphones(), ui.microphones);
        ui.speaker = devicePicker("System default speaker", RoomCall::speakers(), ui.speakers);
        ui.camera = devicePicker("System default camera", RoomCall::cameras(), ui.cameras);
        int row = 0;
        using Row = std::pair<const char*, GtkWidget*>;
        for (const auto& [label, pick] : {Row{"Microphone", ui.microphone}, Row{"Speaker", ui.speaker}, Row{"Camera", ui.camera}}) {
            GtkWidget* name = gtk_label_new(label);
            gtk_label_set_xalign(GTK_LABEL(name), 0);
            gtk_widget_set_hexpand(pick, TRUE);
            gtk_grid_attach(GTK_GRID(grid), name, 0, row, 1, 1);
            gtk_grid_attach(GTK_GRID(grid), pick, 1, row++, 1, 1);
        }
        gtk_box_append(GTK_BOX(box), grid);
        ui.voice = gtk_button_new_with_mnemonic("Join with _microphone");
        ui.video = gtk_button_new_with_mnemonic("Join with microphone and _camera");
        ui.leave = gtk_button_new_with_mnemonic("_Leave call");
        gtk_widget_set_sensitive(ui.leave, FALSE);
        for (GtkWidget* b : {ui.voice, ui.video, ui.leave}) gtk_box_append(GTK_BOX(box), b);
        gtk_window_set_child(GTK_WINDOW(ui.window), box);
        g_signal_connect(ui.voice, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->call) w->call->start(false, picked(w->callUi.microphone, w->callUi.microphones),
                                        picked(w->callUi.speaker, w->callUi.speakers), {});
        }), this);
        g_signal_connect(ui.video, "clicked", G_CALLBACK(+[](GtkWidget*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->call) w->call->start(true, picked(w->callUi.microphone, w->callUi.microphones),
                                        picked(w->callUi.speaker, w->callUi.speakers), picked(w->callUi.camera, w->callUi.cameras));
        }), this);
        g_signal_connect_swapped(ui.leave, "clicked", G_CALLBACK(gtk_window_destroy), ui.window);
        // Closing the window leaves the call.
        g_signal_connect(ui.window, "destroy", G_CALLBACK(+[](GtkWidget* closed, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->callUi.window != closed) return;
            w->callUi.window = nullptr;
            w->endCall();
        }), this);
        // Qt runs the call: pump it often enough for 20 ms audio blocks.
        callPump = g_timeout_add(10, +[](gpointer self) -> gboolean {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->engine) w->engine->pump();
            return G_SOURCE_CONTINUE;
        }, this);
        gtk_window_present(GTK_WINDOW(ui.window));
    }

    // --- protected rooms (Onyx end-to-end encryption): the Qt client's
    // protected room and device review, off screen, behind windows of ours.
    using PForm = ProtectedBridge::Form;
    using PKind = ProtectedBridge::Kind;
    std::unique_ptr<ProtectedBridge> secure;
    struct FormControl {
        std::string key;
        PKind kind = PKind::note;
        GtkWidget *widget = nullptr, *label = nullptr;
        std::string seen;                  // the form's text when last looked at
        std::vector<std::string> choices;
    };
    struct FormUi {
        GtkWidget* window = nullptr;
        std::vector<FormControl> controls;
        std::set<std::string> rejected;    // entries to put back to the form's text
        guint poll = 0;
        bool updating = false;
    };
    FormUi forms[2];
    FormUi& formUi(PForm form) { return forms[form == PForm::room ? 0 : 1]; }
    GtkWidget *protectedWindow = nullptr, *protectedLive = nullptr, *protectedHistory = nullptr,
              *protectedHistoryBox = nullptr;
    std::string protectedPending;  // the composer text being sealed
    static void wipe(std::string& text) {
        volatile char* p = text.data();
        for (size_t i = 0; i < text.size(); ++i) p[i] = 0;
        text.clear();
    }
    bool protectedUsable() const { return session && session->groupVerified(); }
    ProtectedBridge& bridge() {
        if (secure) return *secure;
        ProtectedBridge::Host host;
        host.verified = [this](ProtectedBridge::Scope& scope) {
            if (!protectedUsable()) return false;
            scope = {server.host, std::uint16_t(server.port), session->serverName(), session->account(), session->nick()};
            return true;
        };
        host.capable = [this] { return session && session->groupCapable(); };
        host.required = [this] { return session && session->groupRequired(); };
        host.channel = [this] { return session ? session->channel() : std::string(); };
        host.requestCaps = [this] { return session && session->requestGroupFeatures(); };
        host.command = [this](const std::string& line) { return session && session->sendOnyxCommand(line); };
        host.sealed = [this](const std::string& line) { return session && session->sendSealed(line); };
        host.holdPolicy = [this] { if (session) session->holdPolicy(); };
        host.readPolicy = [this] { if (session) session->readPolicy(); };
        host.refreshHistory = [this] { return session && session->requestHistory(); };
        host.show = [this](const std::string& sender, const std::string& text, const std::string& time,
                           const std::string&, bool historical) { showProtected(sender, text, time, historical); };
        host.clearShown = [this](bool historicalOnly) { clearProtected(historicalOnly); };
        host.confirm = [this](const std::string& title, const std::string& text, std::function<void()> yes) {
            GtkAlertDialog* dialog = gtk_alert_dialog_new("%s", title.c_str());
            gtk_alert_dialog_set_detail(dialog, text.c_str());
            const char* buttons[] = {"_No", "_Yes", nullptr};
            gtk_alert_dialog_set_buttons(dialog, buttons);
            gtk_alert_dialog_set_cancel_button(dialog, 0);
            gtk_alert_dialog_set_default_button(dialog, 0);
            struct Ask { std::shared_ptr<bool> alive; std::function<void()> yes; };
            GtkWindow* parent = GTK_WINDOW(forms[1].window ? forms[1].window : window);
            gtk_alert_dialog_choose(dialog, parent, nullptr, +[](GObject* source, GAsyncResult* result, gpointer data) {
                std::unique_ptr<Ask> ask(static_cast<Ask*>(data));
                if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, nullptr) == 1 && *ask->alive) ask->yes();
            }, new Ask{alive, std::move(yes)});
            g_object_unref(dialog);
        };
        host.sent = [this] {
            const std::string now = gtk_editable_get_text(GTK_EDITABLE(input));
            if (!protectedPending.empty() && now == protectedPending) gtk_editable_set_text(GTK_EDITABLE(input), "");
            wipe(protectedPending);
            gtk_label_set_text(GTK_LABEL(statusLabel), "Sent, encrypted for the room's members");
        };
        // Encrypted backups of room keys, readable only by you.
        gchar* folder = g_build_filename(g_get_user_data_dir(), "comic-chat", "room-key-backups", nullptr);
        g_mkdir_with_parents(folder, 0700);
        secure = std::make_unique<ProtectedBridge>(std::move(host), folder);
        g_free(folder);
        return *secure;
    }
    // Ends everything protected: on disconnecting and on closing.
    void endProtected() {
        for (PForm form : {PForm::room, PForm::devices})
            if (GtkWidget* w = formUi(form).window) gtk_window_destroy(GTK_WINDOW(w));
        if (secure) secure->reset();
        wipe(protectedPending);
        if (GtkWidget* w = std::exchange(protectedWindow, nullptr)) gtk_window_destroy(GTK_WINDOW(w));
        protectedLive = protectedHistory = protectedHistoryBox = nullptr;
    }
    static std::string clockOf(const std::string& iso) {
        std::string stamp;
        if (GDateTime* when = iso.empty() ? nullptr : g_date_time_new_from_iso8601(iso.c_str(), nullptr)) {
            GDateTime* local = g_date_time_to_local(when);
            gchar* text = g_date_time_format(local, "%H:%M ");
            stamp = text;
            g_free(text);
            g_date_time_unref(local);
            g_date_time_unref(when);
        }
        return stamp;
    }
    void ensureProtectedWindow() {
        if (protectedWindow) return;
        protectedWindow = gtk_window_new();
        const std::string room = session ? session->channel() : std::string();
        gtk_window_set_title(GTK_WINDOW(protectedWindow), ("Protected conversation Â· " + room).c_str());
        gtk_window_set_transient_for(GTK_WINDOW(protectedWindow), GTK_WINDOW(window));
        gtk_window_set_destroy_with_parent(GTK_WINDOW(protectedWindow), TRUE);
        gtk_window_set_default_size(GTK_WINDOW(protectedWindow), 460, 420);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        for (auto margin : {&gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom, &gtk_widget_set_margin_start, &gtk_widget_set_margin_end})
            margin(box, 12);
        GtkWidget* note = gtk_label_new("Messages here are end-to-end encrypted. Type in the main window: what you "
                                        "say in this room is sealed for its verified members.");
        gtk_label_set_wrap(GTK_LABEL(note), TRUE);
        gtk_label_set_xalign(GTK_LABEL(note), 0);
        gtk_widget_add_css_class(note, "dim-label");
        gtk_box_append(GTK_BOX(box), note);
        auto transcript = [](GtkWidget*& view) {
            view = gtk_text_view_new();
            gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
            gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
            gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
            GtkWidget* scroll = gtk_scrolled_window_new();
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
            gtk_widget_set_vexpand(scroll, TRUE);
            return scroll;
        };
        protectedHistoryBox = gtk_expander_new_with_mnemonic("Recovered room _history");
        gtk_expander_set_child(GTK_EXPANDER(protectedHistoryBox), transcript(protectedHistory));
        gtk_widget_set_visible(protectedHistoryBox, FALSE);
        gtk_box_append(GTK_BOX(box), protectedHistoryBox);
        gtk_box_append(GTK_BOX(box), transcript(protectedLive));
        gtk_window_set_child(GTK_WINDOW(protectedWindow), box);
        g_signal_connect(protectedWindow, "destroy", G_CALLBACK(+[](GtkWidget* closed, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->protectedWindow != closed) return;
            w->protectedWindow = w->protectedLive = w->protectedHistory = w->protectedHistoryBox = nullptr;
        }), this);
        gtk_window_present(GTK_WINDOW(protectedWindow));
    }
    void showProtected(const std::string& sender, const std::string& text, const std::string& time, bool historical) {
        ensureProtectedWindow();
        std::string line = clockOf(time);
        if (text.rfind("\001ACTION ", 0) == 0) {
            std::string act = text.substr(8);
            if (!act.empty() && act.back() == '\001') act.pop_back();
            line += "* " + sender + " " + engine->plainText(act);
        } else {
            line += sender + ": " + engine->plainText(text);
        }
        line += "\n";
        GtkWidget* view = historical ? protectedHistory : protectedLive;
        if (historical) gtk_widget_set_visible(protectedHistoryBox, TRUE);
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_buffer_insert(buffer, &end, line.c_str(), -1);
        wipe(line);
        gtk_text_buffer_get_end_iter(buffer, &end);
        GtkTextMark* bottom = gtk_text_buffer_create_mark(buffer, nullptr, &end, FALSE);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(view), bottom);
        gtk_text_buffer_delete_mark(buffer, bottom);
    }
    void clearProtected(bool historicalOnly) {
        if (!protectedWindow) return;
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(protectedHistory)), "", 0);
        gtk_widget_set_visible(protectedHistoryBox, FALSE);
        if (!historicalOnly) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(protectedLive)), "", 0);
    }
    // Room > Protected Roomâ€¦ and Room > Verify Onyx Devicesâ€¦: the forms,
    // field by field, kept in step with the Qt form underneath.
    void showProtectedForm(PForm form) {
        if (!protectedUsable()) {
            appendStatus("Protected rooms need an Onyx account signed in with its password, over TLS with a "
                         "verified certificate");
            return;
        }
        FormUi& ui = formUi(form);
        if (!bridge().present(form)) { appendStatus("This connection cannot use protected rooms now"); return; }
        if (ui.window) {
            gtk_window_present(GTK_WINDOW(ui.window));
            refreshForm(form);
            return;
        }
        ui.window = gtk_window_new();
        const bool room = form == PForm::room;
        gtk_window_set_title(GTK_WINDOW(ui.window),
                             room ? ("Protected Onyx room Â· " + session->channel()).c_str() : "Verify Onyx devices");
        gtk_window_set_transient_for(GTK_WINDOW(ui.window), GTK_WINDOW(window));
        gtk_window_set_destroy_with_parent(GTK_WINDOW(ui.window), TRUE);
        gtk_window_set_default_size(GTK_WINDOW(ui.window), 520, room ? 640 : -1);
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
        for (auto margin : {&gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom, &gtk_widget_set_margin_start, &gtk_widget_set_margin_end})
            margin(grid, 14);
        int row = 0;
        for (const auto& f : bridge().fields(form)) {
            FormControl c;
            c.key = f.key;
            c.kind = f.kind;
            switch (f.kind) {
            case PKind::text:
                c.widget = gtk_entry_new();
                gtk_editable_set_text(GTK_EDITABLE(c.widget), f.text.c_str());
                c.seen = f.text;
                break;
            case PKind::secret:
                c.widget = gtk_password_entry_new();
                gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(c.widget), TRUE);
                break;
            case PKind::choice: {
                GtkStringList* names = gtk_string_list_new(nullptr);
                for (const auto& choice : f.choices) gtk_string_list_append(names, choice.c_str());
                c.widget = gtk_drop_down_new(G_LIST_MODEL(names), nullptr);
                c.choices = f.choices;
                if (f.current >= 0) gtk_drop_down_set_selected(GTK_DROP_DOWN(c.widget), guint(f.current));
                break;
            }
            case PKind::button:
                c.widget = gtk_button_new_with_label(f.text.c_str());
                break;
            case PKind::note:
                c.widget = gtk_label_new(f.text.c_str());
                gtk_label_set_wrap(GTK_LABEL(c.widget), TRUE);
                gtk_label_set_xalign(GTK_LABEL(c.widget), 0);
                gtk_label_set_selectable(GTK_LABEL(c.widget), TRUE);
                c.seen = f.text;
                break;
            }
            g_object_set_data_full(G_OBJECT(c.widget), "key", g_strdup(f.key.c_str()), g_free);
            g_object_set_data(G_OBJECT(c.widget), "form", GINT_TO_POINTER(int(form)));
            if (!f.label.empty()) {
                c.label = gtk_label_new(f.label.c_str());
                gtk_label_set_xalign(GTK_LABEL(c.label), 0);
                gtk_label_set_wrap(GTK_LABEL(c.label), TRUE);
                gtk_widget_set_size_request(c.label, 160, -1);
                gtk_grid_attach(GTK_GRID(grid), c.label, 0, row, 1, 1);
                gtk_accessible_update_property(GTK_ACCESSIBLE(c.widget), GTK_ACCESSIBLE_PROPERTY_LABEL, f.label.c_str(), -1);
            }
            gtk_widget_set_hexpand(c.widget, TRUE);
            if (f.kind == PKind::note && f.label.empty()) gtk_grid_attach(GTK_GRID(grid), c.widget, 0, row++, 2, 1);
            else gtk_grid_attach(GTK_GRID(grid), c.widget, 1, row++, 1, 1);
            gtk_widget_set_sensitive(c.widget, f.enabled);
            switch (f.kind) {
            case PKind::text:
            case PKind::secret:
                g_signal_connect(c.widget, "changed", G_CALLBACK(+[](GtkEditable* entry, gpointer self) {
                    static_cast<ChatWindow*>(self)->formEdited(GTK_WIDGET(entry));
                }), this);
                break;
            case PKind::choice:
                g_signal_connect(c.widget, "notify::selected", G_CALLBACK(+[](GObject* pick, GParamSpec*, gpointer self) {
                    static_cast<ChatWindow*>(self)->formChosen(GTK_WIDGET(pick));
                }), this);
                break;
            case PKind::button:
                g_signal_connect(c.widget, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer self) {
                    static_cast<ChatWindow*>(self)->formPressed(GTK_WIDGET(button));
                }), this);
                break;
            case PKind::note:
                break;
            }
            ui.controls.push_back(std::move(c));
        }
        GtkWidget* scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), grid);
        gtk_window_set_child(GTK_WINDOW(ui.window), scroll);
        g_object_set_data(G_OBJECT(ui.window), "form", GINT_TO_POINTER(int(form)));
        g_signal_connect(ui.window, "destroy", G_CALLBACK(+[](GtkWidget* closed, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            const auto form = PForm(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(closed), "form")));
            FormUi& ui = w->formUi(form);
            if (ui.window != closed) return;
            if (ui.poll) g_source_remove(ui.poll);
            ui = FormUi{};
            if (w->secure) w->secure->dismissed(form);
        }), this);
        // Replies from the server and key work change the form: look often.
        ui.poll = g_timeout_add(250, room ? +[](gpointer self) -> gboolean {
            static_cast<ChatWindow*>(self)->refreshForm(PForm::room);
            return G_SOURCE_CONTINUE;
        } : +[](gpointer self) -> gboolean {
            static_cast<ChatWindow*>(self)->refreshForm(PForm::devices);
            return G_SOURCE_CONTINUE;
        }, this);
        gtk_window_present(GTK_WINDOW(ui.window));
    }
    static std::string formKey(GtkWidget* widget) {
        const char* key = static_cast<const char*>(g_object_get_data(G_OBJECT(widget), "key"));
        return key ? key : "";
    }
    static PForm formOf(GtkWidget* widget) { return PForm(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), "form"))); }
    void formEdited(GtkWidget* entry) {
        const PForm form = formOf(entry);
        FormUi& ui = formUi(form);
        if (ui.updating || !secure) return;
        std::string text = gtk_editable_get_text(GTK_EDITABLE(entry));
        const std::string key = formKey(entry);
        // Refused text is put back by the next look at the form, not from
        // inside this change.
        if (!secure->setText(form, key, text)) ui.rejected.insert(key);  // text is wiped either way
        else refreshForm(form);
    }
    void formChosen(GtkWidget* pick) {
        const PForm form = formOf(pick);
        if (formUi(form).updating || !secure) return;
        const guint at = gtk_drop_down_get_selected(GTK_DROP_DOWN(pick));
        if (at != GTK_INVALID_LIST_POSITION) secure->choose(form, formKey(pick), int(at));
        refreshForm(form);
    }
    void formPressed(GtkWidget* button) {
        const PForm form = formOf(button);
        if (!secure) return;
        const std::string key = formKey(button);
        if (form == PForm::room && key == ProtectedBridge::browseKey) {
            chooseBackupFile();
            return;
        }
        secure->press(form, key);
        refreshForm(form);
    }
    void chooseBackupFile() {
        GtkFileDialog* dialog = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dialog, "Choose an encrypted room backup");
        GFile* folder = g_file_new_for_path(secure->backupDirectory().c_str());
        gtk_file_dialog_set_initial_folder(dialog, folder);
        g_object_unref(folder);
        struct Pick { std::shared_ptr<bool> alive; ChatWindow* window; };
        GtkWindow* parent = GTK_WINDOW(forms[0].window ? forms[0].window : window);
        gtk_file_dialog_open(dialog, parent, nullptr, +[](GObject* source, GAsyncResult* result, gpointer data) {
            std::unique_ptr<Pick> pick(static_cast<Pick*>(data));
            GFile* file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, nullptr);
            if (!file) return;
            char* path = g_file_get_path(file);
            g_object_unref(file);
            ChatWindow* w = pick->window;
            if (path && *pick->alive && w->secure && w->forms[0].window) {
                std::string text = path;
                w->secure->setText(PForm::room, ProtectedBridge::backupFileKey, text);
                w->refreshForm(PForm::room);
            }
            g_free(path);
        }, new Pick{alive, this});
        g_object_unref(dialog);
    }
    void refreshForm(PForm form) {
        FormUi& ui = formUi(form);
        if (!ui.window || !secure) return;
        const auto fields = secure->fields(form);
        ui.updating = true;
        for (auto& c : ui.controls) {
            const auto f = std::find_if(fields.begin(), fields.end(), [&](const auto& field) { return field.key == c.key; });
            const bool shown = f != fields.end();
            gtk_widget_set_visible(c.widget, shown);
            if (c.label) gtk_widget_set_visible(c.label, shown);
            if (!shown) continue;
            if (gtk_widget_get_sensitive(c.widget) != f->enabled) gtk_widget_set_sensitive(c.widget, f->enabled);
            const bool rejected = ui.rejected.erase(c.key) > 0;
            switch (c.kind) {
            case PKind::text:
                // The form changed it (or refused what was typed): show the form's text.
                if ((rejected || f->text != c.seen) && f->text != gtk_editable_get_text(GTK_EDITABLE(c.widget)))
                    gtk_editable_set_text(GTK_EDITABLE(c.widget), f->text.c_str());
                c.seen = f->text;
                break;
            case PKind::secret: {
                // Never read back; the form emptying it (used, or forgotten) empties ours.
                const std::string filled = f->empty ? "" : "1";
                if ((rejected || (filled.empty() && !c.seen.empty())) &&
                    *gtk_editable_get_text(GTK_EDITABLE(c.widget)))
                    gtk_editable_set_text(GTK_EDITABLE(c.widget), "");
                c.seen = filled;
                break;
            }
            case PKind::choice:
                if (f->choices != c.choices) {
                    GtkStringList* names = gtk_string_list_new(nullptr);
                    for (const auto& choice : f->choices) gtk_string_list_append(names, choice.c_str());
                    gtk_drop_down_set_model(GTK_DROP_DOWN(c.widget), G_LIST_MODEL(names));
                    g_object_unref(names);
                    c.choices = f->choices;
                }
                if (gtk_drop_down_get_selected(GTK_DROP_DOWN(c.widget)) !=
                    (f->current >= 0 ? guint(f->current) : GTK_INVALID_LIST_POSITION))
                    gtk_drop_down_set_selected(GTK_DROP_DOWN(c.widget), f->current >= 0 ? guint(f->current) : GTK_INVALID_LIST_POSITION);
                break;
            case PKind::button:
                if (f->text != gtk_button_get_label(GTK_BUTTON(c.widget)))
                    gtk_button_set_label(GTK_BUTTON(c.widget), f->text.c_str());
                break;
            case PKind::note:
                if (f->text != c.seen) {
                    gtk_label_set_text(GTK_LABEL(c.widget), f->text.c_str());
                    c.seen = f->text;
                }
                break;
            }
        }
        ui.updating = false;
    }
    // What you type into a protected room goes through the bridge.
    void sendProtected(const std::string& text, bool action) {
        std::string payload = action ? "\001ACTION " + text + "\001" : text;
        if (payload.size() > 3031) {
            wipe(payload);
            appendStatus("Protected text is limited to 3031 UTF-8 bytes");
            return;
        }
        if (bridge().submit(payload)) {
            protectedPending = text;
            gtk_label_set_text(GTK_LABEL(statusLabel), "Checking current room membership before the encrypted sendâ€¦");
        } else {
            appendStatus("Review the protected room and its confirmed epoch before sending (Room > Protected Room)");
        }
    }

    // --- room, member and alert tools (the original's Room, Member and
    // Tools menus)
    bool online() const { return session && session->registered(); }
    bool inRoom() const { return online() && !session->channel().empty(); }
    static std::vector<std::string> splitList(const std::string& text) {
        std::vector<std::string> out;
        size_t start = 0;
        while (start <= text.size()) {
            const size_t comma = text.find(',', start);
            std::string item = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            if (!item.empty()) out.push_back(item);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        return out;
    }
    static std::string joinList(const std::vector<std::string>& items) {
        std::string out;
        for (const auto& item : items) out += (out.empty() ? "" : ",") + item;
        return out;
    }
    static std::vector<std::string> watchedPeople() { return splitList(configString("notify", "people")); }
    static bool notifyOn(const char* key) { return configString("notify", key, "1") != "0"; }
    // The member chosen in the member list, or empty.
    std::string selectedMember() const {
        GList* chosen = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(memberList));
        std::string nick;
        if (chosen) {
            nick = nickOf(GTK_FLOW_BOX_CHILD(chosen->data));
        }
        g_list_free(chosen);
        return nick;
    }
    // A one-line question; answer() runs with the text when OK is pressed.
    void askText(const std::string& title, const std::string& prompt, const std::string& initial,
                 std::function<void(const std::string&)> answer) {
        GtkWidget* dialog = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(dialog), title.c_str());
        gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
        gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
        gtk_window_set_default_size(GTK_WINDOW(dialog), 380, -1);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_widget_set_margin_start(box, 16);
        gtk_widget_set_margin_end(box, 16);
        gtk_widget_set_margin_top(box, 16);
        gtk_widget_set_margin_bottom(box, 16);
        GtkWidget* label = gtk_label_new(prompt.c_str());
        gtk_label_set_wrap(GTK_LABEL(label), TRUE);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        GtkWidget* entry = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(entry), initial.c_str());
        gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
        GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(buttons, GTK_ALIGN_END);
        GtkWidget* cancelButton = gtk_button_new_with_mnemonic("_Cancel");
        GtkWidget* ok = gtk_button_new_with_mnemonic("_OK");
        gtk_widget_add_css_class(ok, "suggested-action");
        gtk_box_append(GTK_BOX(buttons), cancelButton);
        gtk_box_append(GTK_BOX(buttons), ok);
        gtk_box_append(GTK_BOX(box), label);
        gtk_box_append(GTK_BOX(box), entry);
        gtk_box_append(GTK_BOX(box), buttons);
        gtk_window_set_child(GTK_WINDOW(dialog), box);
        gtk_window_set_default_widget(GTK_WINDOW(dialog), ok);
        struct Ask { std::function<void(const std::string&)> answer; GtkWidget* entry; };
        g_object_set_data_full(G_OBJECT(dialog), "ask", new Ask{std::move(answer), entry},
                               +[](gpointer a) { delete static_cast<Ask*>(a); });
        g_signal_connect_swapped(cancelButton, "clicked", G_CALLBACK(gtk_window_destroy), dialog);
        g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton*, gpointer dialog) {
            auto* ask = static_cast<Ask*>(g_object_get_data(G_OBJECT(dialog), "ask"));
            const std::string text = gtk_editable_get_text(GTK_EDITABLE(ask->entry));
            auto answer = ask->answer;
            gtk_window_destroy(GTK_WINDOW(dialog));
            if (answer) answer(text);
        }), dialog);
        gtk_window_present(GTK_WINDOW(dialog));
    }
    // Member menu and member-list actions: "what" acts on the selected
    // member, "what:nick" on that member.
    void memberAction(const std::string& request) {
        const auto colon = request.find(':');
        const std::string what = request.substr(0, colon);
        const std::string nick = colon == std::string::npos ? selectedMember() : request.substr(colon + 1);
        if (nick.empty()) {
            if (!online()) { flashStatus("Connect to a server first"); return; }
            if (what == "query" || what == "whois" || what == "ignore") {
                const char* title = what == "query" ? "Query" : what == "whois" ? "Whois" : "Ignore";
                const char* prompt = what == "query" ? "Nickname to talk to:"
                    : what == "whois" ? "Nickname to look up:" : "Nickname to ignore, or to stop ignoring:";
                askText(title, prompt, {}, [this, what](const std::string& answer) {
                    const std::string trimmed = answer.substr(0, answer.find(' '));
                    if (!trimmed.empty()) memberAction(what + ":" + trimmed);
                });
                return;
            }
            flashStatus("Choose a member first");
            return;
        }
        if (what == "profile") { requestProfile(nick); return; }
        if (what == "query") { openQuery(nick, true); return; }
        if (what == "notify") { addToNotifications(nick); return; }
        if (!online()) { appendStatus("Connect to a server first"); return; }
        const bool self = g_ascii_strcasecmp(nick.c_str(), session->nick().c_str()) == 0;
        if (what == "ping" || what == "version" || what == "time") {
            session->ctcp(nick, what == "ping" ? "PING" : what == "version" ? "VERSION" : "TIME");
            eventLine(frontText(), "alert", "-> [" + nick + "] " + (what == "ping" ? "PING" : what == "version" ? "VERSION" : "TIME"));
        } else if (what == "whois") {
            session->whois(nick);
        } else if (what == "ignore") {
            const std::string key = lowered(nick);
            if (const auto found = menuIgnores.find(key); found != menuIgnores.end()) {
                flood.unignore(found->second);
                menuIgnores.erase(found);
                appendStatus("You are no longer ignoring " + nick);
                refreshMembers();
            } else if (!self) {
                const std::string mask = flood.ignore(nick, 0, "by you");
                menuIgnores[key] = mask.empty() ? nick : mask;
                appendStatus("Ignoring " + nick);
                refreshMembers();
            }
        } else if (what == "invite") {
            askText("Invite", "Invite " + nick + " to the room:", session->channel(), [this, nick](const std::string& room) {
                if (online() && !room.empty()) session->invite(nick, room.substr(0, room.find(' ')));
            });
        } else if (!session->isOperator()) {
            appendStatus("Only a room operator can do that");
        } else if (what == "kick" || what == "ban") {
            const bool kick = what == "kick";
            askText(kick ? "Kick" : "Ban",
                    (kick ? "Remove " : "Ban and remove ") + nick + (kick ? " from " : " from ") + session->channel() +
                        ". Reason (optional):",
                    {}, [this, nick, kick](const std::string& reason) {
                        if (!inRoom()) return;
                        const bool sent = kick ? session->kick(nick, reason.substr(0, 300)) : session->ban(nick, reason.substr(0, 300));
                        if (!sent) appendStatus("Only a room operator can do that");
                    });
        } else {
            static const std::map<std::string, std::string> modes{{"op", "+o"}, {"deop", "-o"}, {"voice", "+v"}, {"devoice", "-v"}};
            if (const auto mode = modes.find(what); mode != modes.end() && !session->memberMode(nick, mode->second))
                appendStatus("Only a room operator can do that");
        }
    }
    static void appendMemberItems(GMenu* model, const std::string& nick) {
        auto item = [&](GMenu* part, const char* label, const char* what) {
            GMenuItem* entry = g_menu_item_new(label, nullptr);
            g_menu_item_set_action_and_target_value(entry, "win.member",
                g_variant_new_string(nick.empty() ? what : (std::string(what) + ":" + nick).c_str()));
            g_menu_append_item(part, entry);
            g_object_unref(entry);
        };
        GMenu* talk = g_menu_new();
        item(talk, "_Query", "query");
        item(talk, "_Whois", "whois");
        item(talk, "Get _Profile", "profile");
        GMenu* ctcp = g_menu_new();
        item(ctcp, "_Ping", "ping");
        item(ctcp, "_Version", "version");
        item(ctcp, "_Time", "time");
        g_menu_append_submenu(talk, "C_TCP", G_MENU_MODEL(ctcp));
        g_object_unref(ctcp);
        item(talk, "I_gnore / Stop Ignoring", "ignore");
        item(talk, "Add to _Notifications", "notify");
        item(talk, "In_vite to Room…", "invite");
        g_menu_append_section(model, nullptr, G_MENU_MODEL(talk));
        g_object_unref(talk);
        GMenu* ops = g_menu_new();
        item(ops, "Make _Operator", "op");
        item(ops, "Take Op_erator", "deop");
        item(ops, "Give _Voice", "voice");
        item(ops, "Take V_oice", "devoice");
        item(ops, "_Kick…", "kick");
        item(ops, "_Ban…", "ban");
        g_menu_append_section(model, nullptr, G_MENU_MODEL(ops));
        g_object_unref(ops);
    }

    // Room > Room List.
    GtkWidget *roomListWindow = nullptr, *roomListBox = nullptr, *roomListStatus = nullptr;
    std::string roomFilter;
    int roomCount = 0;
    void showRoomList() {
        if (!online()) { appendStatus("Connect to a server first"); return; }
        if (!roomListWindow) {
            roomListWindow = gtk_window_new();
            gtk_window_set_title(GTK_WINDOW(roomListWindow), "Room List");
            gtk_window_set_transient_for(GTK_WINDOW(roomListWindow), GTK_WINDOW(window));
            gtk_window_set_default_size(GTK_WINDOW(roomListWindow), 620, 460);
            g_signal_connect(roomListWindow, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer self) {
                auto* w = static_cast<ChatWindow*>(self);
                w->roomListWindow = w->roomListBox = w->roomListStatus = nullptr;
            }), this);
            GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
            gtk_widget_set_margin_start(box, 12);
            gtk_widget_set_margin_end(box, 12);
            gtk_widget_set_margin_top(box, 12);
            gtk_widget_set_margin_bottom(box, 12);
            GtkWidget* search = gtk_search_entry_new();
            gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), "Show rooms whose name or topic contains…");
            g_signal_connect(search, "search-changed", G_CALLBACK(+[](GtkSearchEntry* entry, gpointer self) {
                auto* w = static_cast<ChatWindow*>(self);
                w->roomFilter = lowered(gtk_editable_get_text(GTK_EDITABLE(entry)));
                if (w->roomListBox) gtk_list_box_invalidate_filter(GTK_LIST_BOX(w->roomListBox));
            }), this);
            roomListBox = gtk_list_box_new();
            gtk_widget_set_name(roomListBox, "room-list");
            gtk_list_box_set_filter_func(GTK_LIST_BOX(roomListBox), +[](GtkListBoxRow* row, gpointer self) -> gboolean {
                const auto* w = static_cast<ChatWindow*>(self);
                const char* text = static_cast<const char*>(g_object_get_data(G_OBJECT(row), "search"));
                return w->roomFilter.empty() || (text && std::string(text).find(w->roomFilter) != std::string::npos);
            }, this, nullptr);
            g_signal_connect(roomListBox, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer self) {
                static_cast<ChatWindow*>(self)->joinListedRoom(row);
            }), this);
            GtkWidget* scroll = gtk_scrolled_window_new();
            gtk_widget_set_vexpand(scroll, TRUE);
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), roomListBox);
            roomListStatus = gtk_label_new("");
            gtk_label_set_xalign(GTK_LABEL(roomListStatus), 0);
            GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_widget_set_halign(buttons, GTK_ALIGN_END);
            GtkWidget* refresh = gtk_button_new_with_mnemonic("_Refresh");
            GtkWidget* join = gtk_button_new_with_mnemonic("_Join");
            gtk_widget_add_css_class(join, "suggested-action");
            gtk_box_append(GTK_BOX(buttons), refresh);
            gtk_box_append(GTK_BOX(buttons), join);
            g_signal_connect(refresh, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
                auto* w = static_cast<ChatWindow*>(self);
                if (w->online()) { w->roomListBegin(); w->session->listRooms(); }
            }), this);
            g_signal_connect(join, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
                auto* w = static_cast<ChatWindow*>(self);
                if (w->roomListBox) w->joinListedRoom(gtk_list_box_get_selected_row(GTK_LIST_BOX(w->roomListBox)));
            }), this);
            gtk_box_append(GTK_BOX(box), search);
            gtk_box_append(GTK_BOX(box), scroll);
            gtk_box_append(GTK_BOX(box), roomListStatus);
            gtk_box_append(GTK_BOX(box), buttons);
            gtk_window_set_child(GTK_WINDOW(roomListWindow), box);
            roomListBegin();
            session->listRooms();
        }
        gtk_window_present(GTK_WINDOW(roomListWindow));
    }
    void joinListedRoom(GtkListBoxRow* row) {
        const char* room = row ? static_cast<const char*>(g_object_get_data(G_OBJECT(row), "room")) : nullptr;
        if (!room || !online()) return;
        joinRoom(room);
        if (roomListWindow) gtk_window_destroy(GTK_WINDOW(roomListWindow));
    }
    void roomListBegin() {
        if (!roomListBox) return;
        gtk_list_box_set_sort_func(GTK_LIST_BOX(roomListBox), nullptr, nullptr, nullptr);
        while (GtkWidget* child = gtk_widget_get_first_child(roomListBox)) gtk_list_box_remove(GTK_LIST_BOX(roomListBox), child);
        roomCount = 0;
        gtk_label_set_text(GTK_LABEL(roomListStatus), "Asking the server for its rooms…");
    }
    void roomListAdd(const std::string& room, int people, const std::string& topic) {
        if (!roomListBox || roomCount >= 20000) return;
        ++roomCount;
        GtkWidget* row = gtk_list_box_row_new();
        GtkWidget* line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_set_margin_start(line, 6);
        gtk_widget_set_margin_end(line, 6);
        gtk_widget_set_margin_top(line, 3);
        gtk_widget_set_margin_bottom(line, 3);
        GtkWidget* name = gtk_label_new(room.c_str());
        gtk_label_set_xalign(GTK_LABEL(name), 0);
        gtk_label_set_width_chars(GTK_LABEL(name), 18);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        GtkWidget* count = gtk_label_new(std::to_string(people).c_str());
        gtk_label_set_width_chars(GTK_LABEL(count), 5);
        gtk_label_set_xalign(GTK_LABEL(count), 1);
        const std::string shortTopic = topic.substr(0, 400);
        GtkWidget* about = gtk_label_new(shortTopic.c_str());
        gtk_label_set_xalign(GTK_LABEL(about), 0);
        gtk_label_set_ellipsize(GTK_LABEL(about), PANGO_ELLIPSIZE_END);
        gtk_widget_set_hexpand(about, TRUE);
        gtk_widget_set_tooltip_text(about, shortTopic.c_str());
        gtk_box_append(GTK_BOX(line), name);
        gtk_box_append(GTK_BOX(line), count);
        gtk_box_append(GTK_BOX(line), about);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), line);
        g_object_set_data_full(G_OBJECT(row), "room", g_strdup(room.c_str()), g_free);
        g_object_set_data_full(G_OBJECT(row), "search", g_strdup(lowered(room + " " + shortTopic).c_str()), g_free);
        g_object_set_data(G_OBJECT(row), "people", GINT_TO_POINTER(people));
        gtk_list_box_append(GTK_LIST_BOX(roomListBox), row);
    }
    void roomListEnd() {
        if (!roomListBox) return;
        // Busiest rooms first, sorted once the list is complete.
        gtk_list_box_set_sort_func(GTK_LIST_BOX(roomListBox), +[](GtkListBoxRow* a, GtkListBoxRow* b, gpointer) -> int {
            return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "people")) -
                   GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "people"));
        }, nullptr, nullptr);
        gtk_label_set_text(GTK_LABEL(roomListStatus), (std::to_string(roomCount) + (roomCount == 1 ? " room" : " rooms")).c_str());
    }

    // Room > Room Properties: the topic and the room's modes.
    struct Properties {
        GtkWidget* window = nullptr;
        GtkWidget* topic = nullptr;
        std::vector<std::pair<char, GtkWidget*>> flags;
        GtkWidget* key = nullptr;
        GtkWidget* limit = nullptr;
        std::string room, topicWas, flagsWas, keyWas;
        int limitWas = 0;
    };
    std::unique_ptr<Properties> properties;
    void showRoomProperties() {
        if (!inRoom()) { appendStatus("Join a room first"); return; }
        if (properties) gtk_window_destroy(GTK_WINDOW(properties->window));
        properties = std::make_unique<Properties>();
        Properties& p = *properties;
        p.room = session->channel();
        const bool op = session->isOperator();
        p.window = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(p.window), ("Room Properties - " + p.room).c_str());
        gtk_window_set_transient_for(GTK_WINDOW(p.window), GTK_WINDOW(window));
        gtk_window_set_default_size(GTK_WINDOW(p.window), 440, -1);
        g_signal_connect(p.window, "destroy", G_CALLBACK(+[](GtkWidget* dialog, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->properties && w->properties->window == dialog) w->properties.reset();
        }), this);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_set_margin_start(box, 16);
        gtk_widget_set_margin_end(box, 16);
        gtk_widget_set_margin_top(box, 16);
        gtk_widget_set_margin_bottom(box, 16);
        GtkWidget* topicLabel = gtk_label_new("Topic");
        gtk_label_set_xalign(GTK_LABEL(topicLabel), 0);
        gtk_widget_add_css_class(topicLabel, "heading");
        p.topic = gtk_entry_new();
        gtk_widget_set_name(p.topic, "room-topic");
        gtk_editable_set_text(GTK_EDITABLE(p.topic), current().topic.c_str());
        p.topicWas = current().topic;
        gtk_editable_set_editable(GTK_EDITABLE(p.topic), op);
        gtk_box_append(GTK_BOX(box), topicLabel);
        gtk_box_append(GTK_BOX(box), p.topic);
        GtkWidget* settingsLabel = gtk_label_new("Room settings");
        gtk_label_set_xalign(GTK_LABEL(settingsLabel), 0);
        gtk_widget_add_css_class(settingsLabel, "heading");
        gtk_box_append(GTK_BOX(box), settingsLabel);
        static const std::pair<char, const char*> kFlags[] = {
            {'t', "Only operators change the _topic"},
            {'n', "No messages from _outside the room"},
            {'m', "_Moderated: only operators and voiced members talk"},
            {'i', "_Invitation only"},
            {'s', "_Secret: not shown in the room list"},
        };
        for (const auto& [mode, label] : kFlags) {
            GtkWidget* check = gtk_check_button_new_with_mnemonic(label);
            gtk_widget_set_sensitive(check, op);
            p.flags.emplace_back(mode, check);
            gtk_box_append(GTK_BOX(box), check);
        }
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
        p.key = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(p.key), "None");
        gtk_widget_set_sensitive(p.key, op);
        p.limit = gtk_spin_button_new_with_range(0, 100000, 1);
        gtk_widget_set_sensitive(p.limit, op);
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new_with_mnemonic("Room _password:"), 0, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), p.key, 1, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new_with_mnemonic("Most _people (0: no limit):"), 0, 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), p.limit, 1, 1, 1, 1);
        gtk_box_append(GTK_BOX(box), grid);
        if (!op) {
            GtkWidget* note = gtk_label_new("Only a room operator can change these.");
            gtk_label_set_xalign(GTK_LABEL(note), 0);
            gtk_widget_add_css_class(note, "dim-label");
            gtk_box_append(GTK_BOX(box), note);
        }
        GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(buttons, GTK_ALIGN_END);
        GtkWidget* closeButton = gtk_button_new_with_mnemonic(op ? "_Cancel" : "_Close");
        g_signal_connect_swapped(closeButton, "clicked", G_CALLBACK(gtk_window_destroy), p.window);
        gtk_box_append(GTK_BOX(buttons), closeButton);
        if (op) {
            GtkWidget* ok = gtk_button_new_with_mnemonic("_OK");
            gtk_widget_add_css_class(ok, "suggested-action");
            g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton*, gpointer self) {
                static_cast<ChatWindow*>(self)->applyRoomProperties();
            }), this);
            gtk_box_append(GTK_BOX(buttons), ok);
        }
        gtk_box_append(GTK_BOX(box), buttons);
        gtk_window_set_child(GTK_WINDOW(p.window), box);
        session->requestModes();
        gtk_window_present(GTK_WINDOW(p.window));
    }
    void roomModes(const std::string& room, const std::string& modes, const std::vector<std::string>& arguments) {
        if (!properties || g_ascii_strcasecmp(room.c_str(), properties->room.c_str()) != 0) {
            std::string text = room + " " + modes;
            for (const auto& argument : arguments) text += " " + argument;
            appendStatus(text);
            return;
        }
        Properties& p = *properties;
        p.flagsWas.clear();
        p.keyWas.clear();
        p.limitWas = 0;
        size_t next = 0;
        for (const char mode : modes) {
            if (mode == '+') continue;
            if (mode == 'k' || mode == 'l') {
                const std::string value = next < arguments.size() ? arguments[next++] : std::string();
                if (mode == 'k') p.keyWas = value == "*" ? std::string() : value;
                else p.limitWas = std::atoi(value.c_str());
                continue;
            }
            p.flagsWas += mode;
        }
        for (const auto& [mode, check] : p.flags)
            gtk_check_button_set_active(GTK_CHECK_BUTTON(check), p.flagsWas.find(mode) != std::string::npos);
        gtk_editable_set_text(GTK_EDITABLE(p.key), p.keyWas.c_str());
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(p.limit), p.limitWas);
    }
    void applyRoomProperties() {
        if (!properties) return;
        Properties& p = *properties;
        if (inRoom() && g_ascii_strcasecmp(p.room.c_str(), session->channel().c_str()) == 0) {
            const std::string topic = gtk_editable_get_text(GTK_EDITABLE(p.topic));
            if (topic != p.topicWas) session->setTopic(topic.substr(0, 390));
            std::string add, remove, addArgs, removeArgs;
            for (const auto& [mode, check] : p.flags) {
                const bool on = gtk_check_button_get_active(GTK_CHECK_BUTTON(check));
                const bool was = p.flagsWas.find(mode) != std::string::npos;
                if (on && !was) add += mode;
                if (!on && was) remove += mode;
            }
            std::string key = gtk_editable_get_text(GTK_EDITABLE(p.key));
            key = key.substr(0, key.find(' '));
            if (key != p.keyWas) {
                if (!p.keyWas.empty()) { remove += 'k'; removeArgs += " " + p.keyWas; }
                if (!key.empty()) { add += 'k'; addArgs += " " + key; }
            }
            const int limit = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(p.limit));
            if (limit != p.limitWas) {
                if (limit > 0) { add += 'l'; addArgs += " " + std::to_string(limit); }
                else remove += 'l';
            }
            std::string change;
            if (!remove.empty()) change += "-" + remove;
            if (!add.empty()) change += "+" + add;
            if (!change.empty() && !session->setModes(change + removeArgs + addArgs))
                appendStatus("Only a room operator can change the room's settings");
        }
        gtk_window_destroy(GTK_WINDOW(p.window));
    }

    // Tools > Away.
    bool awayNow = false;
    void setAwayState(bool away) {
        awayNow = away;
        if (GAction* action = g_action_map_lookup_action(G_ACTION_MAP(window), "away"))
            g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(away));
        appendStatus(away ? "You are marked as away" : "You are back");
    }
    void toggleAway() {
        if (!online()) { appendStatus("Connect to a server first"); setAwayState(false); return; }
        if (awayNow) { session->setAway({}); return; }
        // The menu's check follows the server's answer, not the click.
        if (GAction* action = g_action_map_lookup_action(G_ACTION_MAP(window), "away"))
            g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(false));
        askText("Away", "Message for people who talk to you:", configString("notify", "away", "I am away from my computer"),
                [this](const std::string& message) {
                    if (message.empty() || !online()) return;
                    setConfigString("notify", "away", message);
                    session->setAway(message.substr(0, 300));
                });
    }

    // Tools > Notifications and the alerts they give.
    std::set<std::string> watchOnline;  // folded nicknames
    std::map<std::string, std::string> menuIgnores;  // folded nick -> ignored mask
    void alertUser(const std::string& title, const std::string& body, bool always = false) {
        if (!always && gtk_window_is_active(GTK_WINDOW(window))) return;
        GNotification* note = g_notification_new(title.c_str());
        g_notification_set_body(note, body.substr(0, 200).c_str());
        g_application_send_notification(G_APPLICATION(app), "comic-chat-alert", note);
        g_object_unref(note);
    }
    bool mentionsMe(const std::string& text) const {
        if (!session || session->nick().empty()) return false;
        const std::string haystack = lowered(text), nick = lowered(session->nick());
        for (size_t at = haystack.find(nick); at != std::string::npos; at = haystack.find(nick, at + 1)) {
            const size_t end = at + nick.size();
            const bool before = at == 0 || !g_ascii_isalnum(haystack[at - 1]);
            const bool after = end >= haystack.size() || !g_ascii_isalnum(haystack[end]);
            if (before && after) return true;
        }
        return false;
    }
    void watchChanged(const std::string& nick, bool isOnline) {
        const std::string key = lowered(nick);
        const bool was = watchOnline.count(key) > 0;
        if (isOnline) watchOnline.insert(key); else watchOnline.erase(key);
        if (was == isOnline) return;
        const std::string text = nick + (isOnline ? " is online" : " went offline");
        appendStatus(text);
        alertUser("Comic Chat", text, true);
    }
    void showNotifications() {
        GtkWidget* dialog = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(dialog), "Notifications");
        gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
        gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
        gtk_window_set_default_size(GTK_WINDOW(dialog), 380, 440);
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_set_margin_start(box, 16);
        gtk_widget_set_margin_end(box, 16);
        gtk_widget_set_margin_top(box, 16);
        gtk_widget_set_margin_bottom(box, 16);
        GtkWidget* intro = gtk_label_new("Tell me when these people come online or go offline:");
        gtk_label_set_wrap(GTK_LABEL(intro), TRUE);
        gtk_label_set_xalign(GTK_LABEL(intro), 0);
        GtkWidget* list = gtk_list_box_new();
        auto addRow = [this, list](const std::string& nick) {
            GtkWidget* label = gtk_label_new(nick.c_str());
            gtk_label_set_xalign(GTK_LABEL(label), 0);
            gtk_widget_set_margin_start(label, 6);
            gtk_widget_set_margin_top(label, 3);
            gtk_widget_set_margin_bottom(label, 3);
            if (watchOnline.count(lowered(nick))) {
                gtk_widget_add_css_class(label, "heading");
                gtk_widget_set_tooltip_text(label, "Online now");
            }
            gtk_list_box_append(GTK_LIST_BOX(list), label);
        };
        for (const auto& nick : watchedPeople()) addRow(nick);
        GtkWidget* scroll = gtk_scrolled_window_new();
        gtk_widget_set_vexpand(scroll, TRUE);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget* nick = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(nick), "Nickname");
        gtk_widget_set_hexpand(nick, TRUE);
        GtkWidget* add = gtk_button_new_with_mnemonic("_Add");
        GtkWidget* remove = gtk_button_new_with_mnemonic("_Remove");
        gtk_box_append(GTK_BOX(row), nick);
        gtk_box_append(GTK_BOX(row), add);
        gtk_box_append(GTK_BOX(row), remove);
        GtkWidget* mentions = gtk_check_button_new_with_mnemonic("Alert me when someone says my _name");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(mentions), notifyOn("mentions"));
        GtkWidget* privates = gtk_check_button_new_with_mnemonic("Alert me about _private messages");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(privates), notifyOn("private"));
        GtkWidget* note = gtk_label_new("People online are shown in bold. Alerts appear when this window is not in front.");
        gtk_label_set_wrap(GTK_LABEL(note), TRUE);
        gtk_label_set_xalign(GTK_LABEL(note), 0);
        gtk_widget_add_css_class(note, "dim-label");
        GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(buttons, GTK_ALIGN_END);
        GtkWidget* cancelButton = gtk_button_new_with_mnemonic("_Cancel");
        GtkWidget* ok = gtk_button_new_with_mnemonic("_OK");
        gtk_widget_add_css_class(ok, "suggested-action");
        gtk_box_append(GTK_BOX(buttons), cancelButton);
        gtk_box_append(GTK_BOX(buttons), ok);
        for (GtkWidget* part : {intro, scroll, row, mentions, privates, note, buttons}) gtk_box_append(GTK_BOX(box), part);
        gtk_window_set_child(GTK_WINDOW(dialog), box);
        struct Notify {
            ChatWindow* window;
            GtkWidget *dialog, *list, *nick, *mentions, *privates;
            std::function<void(const std::string&)> addRow;
        };
        auto* state = new Notify{this, dialog, list, nick, mentions, privates, addRow};
        g_object_set_data_full(G_OBJECT(dialog), "notify", state, +[](gpointer n) { delete static_cast<Notify*>(n); });
        auto addPerson = +[](GtkWidget*, gpointer data) {
            auto* n = static_cast<Notify*>(data);
            std::string name = gtk_editable_get_text(GTK_EDITABLE(n->nick));
            name = name.substr(0, name.find(' '));
            if (name.empty() || name[0] == '#' || name.size() > 64) return;
            for (GtkWidget* child = gtk_widget_get_first_child(n->list); child; child = gtk_widget_get_next_sibling(child)) {
                GtkWidget* label = gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(child));
                if (label && g_ascii_strcasecmp(gtk_label_get_text(GTK_LABEL(label)), name.c_str()) == 0) return;
            }
            n->addRow(name);
            gtk_editable_set_text(GTK_EDITABLE(n->nick), "");
        };
        g_signal_connect(add, "clicked", G_CALLBACK(addPerson), state);
        g_signal_connect(nick, "activate", G_CALLBACK(addPerson), state);
        g_signal_connect(remove, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
            auto* n = static_cast<Notify*>(data);
            if (GtkListBoxRow* chosen = gtk_list_box_get_selected_row(GTK_LIST_BOX(n->list)))
                gtk_list_box_remove(GTK_LIST_BOX(n->list), GTK_WIDGET(chosen));
        }), state);
        g_signal_connect_swapped(cancelButton, "clicked", G_CALLBACK(gtk_window_destroy), dialog);
        g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton*, gpointer data) {
            auto* n = static_cast<Notify*>(data);
            std::vector<std::string> after;
            for (GtkWidget* child = gtk_widget_get_first_child(n->list); child; child = gtk_widget_get_next_sibling(child))
                if (GtkWidget* label = gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(child)))
                    after.emplace_back(gtk_label_get_text(GTK_LABEL(label)));
            n->window->applyNotifications(after, gtk_check_button_get_active(GTK_CHECK_BUTTON(n->mentions)),
                                          gtk_check_button_get_active(GTK_CHECK_BUTTON(n->privates)));
            gtk_window_destroy(GTK_WINDOW(n->dialog));
        }), state);
        gtk_window_present(GTK_WINDOW(dialog));
    }
    void applyNotifications(const std::vector<std::string>& after, bool mentions, bool privates) {
        const auto before = watchedPeople();
        setConfigString("notify", "people", joinList(after));
        setConfigString("notify", "mentions", mentions ? "1" : "0");
        setConfigString("notify", "private", privates ? "1" : "0");
        if (!online()) return;
        if (!session->monitorSupported()) {
            if (!after.empty()) appendStatus("This server cannot tell you when people come online");
            return;
        }
        auto has = [](const std::vector<std::string>& list, const std::string& nick) {
            return std::any_of(list.begin(), list.end(), [&](const std::string& item) {
                return g_ascii_strcasecmp(item.c_str(), nick.c_str()) == 0;
            });
        };
        std::vector<std::string> added, removed;
        for (const auto& nick : after) if (!has(before, nick)) added.push_back(nick);
        for (const auto& nick : before) if (!has(after, nick)) { removed.push_back(nick); watchOnline.erase(lowered(nick)); }
        if (!removed.empty()) session->watch(removed, false);
        if (!added.empty()) session->watch(added, true);
    }

    void addToNotifications(const std::string& nick) {
        auto people = watchedPeople();
        for (const auto& person : people)
            if (g_ascii_strcasecmp(person.c_str(), nick.c_str()) == 0) {
                eventLine(frontText(), "info", "* " + nick + " is already in your notifications");
                return;
            }
        people.push_back(nick);
        applyNotifications(people, notifyOn("mentions"), notifyOn("private"));
        eventLine(frontText(), "info", "* Added " + nick + " to your notifications");
    }

    // Help > Comic Chat Help: the built-in guide, so it works offline.
    void showHelp() {
        GtkWidget* dialog = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(dialog), "Comic Chat Help");
        gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
        gtk_window_set_default_size(GTK_WINDOW(dialog), 680, 600);
        GtkWidget* view = gtk_text_view_new();
        gtk_widget_set_name(view, "help-text");
        gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
        gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD);
        gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 18);
        gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view), 18);
        gtk_text_view_set_top_margin(GTK_TEXT_VIEW(view), 12);
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        gtk_text_buffer_create_tag(buffer, "title", "weight", PANGO_WEIGHT_BOLD, "scale", 1.6, nullptr);
        gtk_text_buffer_create_tag(buffer, "heading", "weight", PANGO_WEIGHT_BOLD, "scale", 1.2,
                                   "pixels-above-lines", 10, nullptr);
        gtk_text_buffer_create_tag(buffer, "strong", "weight", PANGO_WEIGHT_BOLD, nullptr);
        // The guide's Markdown: headings, bullets and **bold**; lines that
        // continue a paragraph are joined.
        const std::string guide = comic_help::kGuide;
        std::string paragraph;
        GtkTextIter end;
        auto emit = [&](const std::string& text, const char* tag) {
            gtk_text_buffer_get_end_iter(buffer, &end);
            if (tag) { gtk_text_buffer_insert_with_tags_by_name(buffer, &end, text.c_str(), -1, tag, nullptr); return; }
            bool bold = false;
            size_t at = 0;
            while (at <= text.size()) {
                const size_t mark = text.find("**", at);
                const std::string piece = text.substr(at, mark == std::string::npos ? std::string::npos : mark - at);
                gtk_text_buffer_get_end_iter(buffer, &end);
                if (bold) gtk_text_buffer_insert_with_tags_by_name(buffer, &end, piece.c_str(), -1, "strong", nullptr);
                else gtk_text_buffer_insert(buffer, &end, piece.c_str(), -1);
                if (mark == std::string::npos) break;
                bold = !bold;
                at = mark + 2;
            }
        };
        auto flushParagraph = [&] {
            if (paragraph.empty()) return;
            emit(paragraph + "\n", nullptr);
            paragraph.clear();
        };
        size_t start = 0;
        while (start < guide.size()) {
            const size_t newline = guide.find('\n', start);
            const std::string line = guide.substr(start, newline == std::string::npos ? std::string::npos : newline - start);
            start = newline == std::string::npos ? guide.size() : newline + 1;
            if (line.empty()) { flushParagraph(); emit("\n", nullptr); continue; }
            if (line.rfind("# ", 0) == 0) { flushParagraph(); emit(line.substr(2) + "\n", "title"); continue; }
            if (line.rfind("## ", 0) == 0) { flushParagraph(); emit(line.substr(3) + "\n", "heading"); continue; }
            if (line.rfind("- ", 0) == 0) { flushParagraph(); paragraph = "• " + line.substr(2); continue; }
            paragraph += (paragraph.empty() ? "" : " ") + (line.rfind("  ", 0) == 0 ? line.substr(line.find_first_not_of(' ')) : line);
        }
        flushParagraph();
        GtkWidget* scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
        gtk_window_set_child(GTK_WINDOW(dialog), scroll);
        gtk_window_present(GTK_WINDOW(dialog));
    }

    // Edit menu: the focused text field's own clipboard actions.
    void editAction(const char* name) {
        if (GtkWidget* focus = gtk_root_get_focus(GTK_ROOT(window))) gtk_widget_activate_action(focus, name, nullptr);
    }
    // The transcript in front: the room's, or the status tab's.
    GtkWidget* visibleTranscript() const {
        return frontText();
    }
    // Edit > Find: the next match in the text transcript, wrapping around.
    void findText(const std::string& words) {
        if (words.empty()) return;
        if (!statusInFront() && !frontQuery() && !textMode) setTextMode(true);
        GtkWidget* view = visibleTranscript();
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        GtkTextIter from, matchStart, matchEnd;
        GtkTextIter selectionStart, selectionEnd;
        if (gtk_text_buffer_get_selection_bounds(buffer, &selectionStart, &selectionEnd)) from = selectionEnd;
        else gtk_text_buffer_get_start_iter(buffer, &from);
        const auto flags = GtkTextSearchFlags(GTK_TEXT_SEARCH_CASE_INSENSITIVE | GTK_TEXT_SEARCH_TEXT_ONLY);
        bool found = gtk_text_iter_forward_search(&from, words.c_str(), flags, &matchStart, &matchEnd, nullptr);
        if (!found) {
            gtk_text_buffer_get_start_iter(buffer, &from);
            found = gtk_text_iter_forward_search(&from, words.c_str(), flags, &matchStart, &matchEnd, nullptr);
        }
        if (!found) { gtk_label_set_text(GTK_LABEL(statusLabel), ("\"" + words + "\" was not found").c_str()); return; }
        gtk_text_buffer_select_range(buffer, &matchStart, &matchEnd);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(view), &matchStart, 0.1, FALSE, 0, 0);
    }
    std::string lastFind;
    void showFind() {
        askText("Find", "Find in the transcript:", lastFind, [this](const std::string& words) {
            lastFind = words;
            findText(words);
        });
    }
    // View > Install Character or Background…: an .avb or .bgb copied into
    // the art folder, for every room's page.
    void installArt() {
        GtkFileDialog* dialog = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dialog, "Install Character or Background");
        GtkFileFilter* filter = gtk_file_filter_new();
        gtk_file_filter_set_name(filter, "Comic Chat art (*.avb *.bgb)");
        for (const char* suffix : {"avb", "bgb", "AVB", "BGB"}) gtk_file_filter_add_suffix(filter, suffix);
        GListStore* filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
        g_list_store_append(filters, filter);
        gtk_file_dialog_set_filters(dialog, G_LIST_MODEL(filters));
        gtk_file_dialog_set_default_filter(dialog, filter);
        g_object_unref(filters);
        g_object_unref(filter);
        struct Pick { std::shared_ptr<bool> alive; ChatWindow* window; };
        gtk_file_dialog_open(dialog, GTK_WINDOW(window), nullptr, +[](GObject* source, GAsyncResult* result, gpointer data) {
            std::unique_ptr<Pick> pick(static_cast<Pick*>(data));
            GFile* file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, nullptr);
            if (!file) return;
            char* path = g_file_get_path(file);
            char* shown = g_file_get_basename(file);
            g_object_unref(file);
            ChatWindow* w = pick->window;
            std::string error;
            if (path && *pick->alive && w->engine->installArt(path, error)) {
                w->forEachEngine([](ComicEngine& art) { art.refreshArt(); });
                w->refreshPreview();
                w->appendStatus(std::string("Installed ") + (shown ? shown : path) + "; choose it from View > Choose Character or Choose Backdrop");
            } else if (path && *pick->alive) {
                GtkAlertDialog* alert = gtk_alert_dialog_new("%s could not be installed", shown ? shown : "The file");
                gtk_alert_dialog_set_detail(alert, error.c_str());
                gtk_alert_dialog_show(alert, GTK_WINDOW(w->window));
                g_object_unref(alert);
            }
            g_free(shown);
            g_free(path);
        }, new Pick{alive, this});
        g_object_unref(dialog);
    }
    // File > Save Transcript: the text transcript in front, as plain text.
    void saveTranscript() {
        GtkFileDialog* dialog = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dialog, "Save Transcript");
        const Query* query = frontQuery();
        std::string name = query ? query->nick : !statusInFront() && inRoom() ? session->channel() : std::string("status");
        for (char& c : name) if (c == '#' || c == '/' || c == '\\' || c == ':') c = '_';
        gtk_file_dialog_set_initial_name(dialog, (name + ".txt").c_str());
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(visibleTranscript()));
        GtkTextIter start, end;
        gtk_text_buffer_get_bounds(buffer, &start, &end);
        std::string classic;
        GtkTextTag* columns = gtk_text_tag_table_lookup(textTags(), "m");
        for (GtkTextIter at = start; !gtk_text_iter_equal(&at, &end); gtk_text_iter_forward_char(&at)) {
            if (gtk_text_iter_has_tag(&at, columns)) continue;
            char utf8[7] = {};
            g_unichar_to_utf8(gtk_text_iter_get_char(&at), utf8);
            classic += utf8;
        }
        char* text = g_strdup(classic.c_str());
        struct Save { ChatWindow* window; std::string text; };
        auto* save = new Save{this, text ? text : ""};
        g_free(text);
        gtk_file_dialog_save(dialog, GTK_WINDOW(window), nullptr, +[](GObject* source, GAsyncResult* result, gpointer data) {
            std::unique_ptr<Save> save(static_cast<Save*>(data));
            GFile* file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, nullptr);
            if (!file) return;
            GError* error = nullptr;
            if (g_file_replace_contents(file, save->text.data(), save->text.size(), nullptr, FALSE,
                                        G_FILE_CREATE_REPLACE_DESTINATION, nullptr, nullptr, &error)) {
                char* where = g_file_get_parse_name(file);
                save->window->appendStatus(std::string("Saved the transcript to ") + where);
                g_free(where);
            } else {
                save->window->appendStatus(std::string("Could not save the transcript: ") + (error ? error->message : "unknown error"));
                g_clear_error(&error);
            }
            g_object_unref(file);
        }, save);
        g_object_unref(dialog);
    }

    // --- typing: who is typing in the room in front, and telling the room
    // when you are (Tools > Let Others See When I Am Typing).
    std::map<std::string, std::pair<std::string, gint64>> typists;  // folded nick -> nick, expiry
    bool typingActive = false;
    bool shareTyping = configString("chat", "typing", "1") != "0";
    gint64 typingSent = 0;
    unsigned typingTicks = 0;
    GtkWidget* typingLabel = nullptr;
    void noteTyping(const std::string& nick, bool active) {
        const std::string key = lowered(nick);
        if (nick.empty() || (session && key == lowered(session->nick()))) return;
        if (active) {
            if (typists.size() < 64 || typists.count(key)) typists[key] = {nick, g_get_monotonic_time() + 6 * G_USEC_PER_SEC};
        } else if (!typists.erase(key)) {
            return;
        }
        refreshTyping();
    }
    void refreshTyping() {
        const gint64 now = g_get_monotonic_time();
        std::vector<std::string> names;
        for (auto it = typists.begin(); it != typists.end();) {
            if (it->second.second < now) { it = typists.erase(it); continue; }
            names.push_back(it->second.first);
            ++it;
        }
        const std::string text = names.empty() ? std::string()
            : names.size() == 1 ? names[0] + " is typing…"
            : names.size() == 2 ? names[0] + " and " + names[1] + " are typing…"
            : std::string("Several people are typing…");
        if (typingLabel) {
            gtk_label_set_text(GTK_LABEL(typingLabel), text.c_str());
            // The plain client gives the line to the conversation when no one types.
            gtk_widget_set_visible(typingLabel, !text.empty());
        }
    }
    // At most one notice every 3 seconds while you type, and "done" when the
    // line is emptied without being sent.
    void updateTyping() {
        if (!shareTyping || !session || !session->canSpeak()) { typingActive = false; return; }
        const std::string draft = gtk_editable_get_text(GTK_EDITABLE(input));
        const bool typing = draft.find_first_not_of(" \t") != std::string::npos &&
                            (draft[0] != '/' || g_ascii_strncasecmp(draft.c_str(), "/me ", 4) == 0);
        const gint64 now = g_get_monotonic_time();
        if (typing && (!typingActive || now - typingSent > 3 * G_USEC_PER_SEC)) {
            if (session->sendTyping(true)) { typingActive = true; typingSent = now; }
        } else if (!typing && typingActive) {
            typingActive = false;
            session->sendTyping(false);
        }
    }

    // --- Query windows: a tab for each person you talk with privately, as in
    // mIRC. They keep their place in the tab bar, after the rooms.
    struct Query {
        std::string nick;
        GtkWidget *page = nullptr, *view = nullptr, *label = nullptr, *close = nullptr;
        bool unread = false;
    };
    std::vector<std::unique_ptr<Query>> queries;
    int queryAt(const std::string& nick) const {
        for (size_t i = 0; i < queries.size(); ++i)
            if (g_ascii_strcasecmp(queries[i]->nick.c_str(), nick.c_str()) == 0) return int(i);
        return -1;
    }
    GtkWidget* shownPage() const {
        return gtk_notebook_get_nth_page(GTK_NOTEBOOK(tabs), gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs)));
    }
    Query* frontQuery() const {
        GtkWidget* shown = shownPage();
        for (const auto& query : queries)
            if (query->page == shown) return query.get();
        return nullptr;
    }
    bool statusInFront() const { return gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs)) == 0; }
    // The text window in front: where "active window" lines go.
    GtkWidget* frontText() const {
        if (statusInFront()) return statusView;
        if (const Query* query = frontQuery()) return query->view;
        return roomView;
    }
    // A tab's icon says what it is, or that it has something new.
    void setTabIcon(GtkWidget* label, const char* glyph) {
        GtkWidget* box = gtk_widget_get_parent(label);
        auto* icon = box ? static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(box), "icon")) : nullptr;
        if (!icon) return;
        if (GdkTexture* texture = textureOf(engine->icon(glyph, 16, 2))) {
            gtk_image_set_from_paintable(GTK_IMAGE(icon), GDK_PAINTABLE(texture));
            g_object_unref(texture);
        }
    }
    void updateQueryTab(const Query& query) {
        setTabIcon(query.label, query.unread ? "glyphs/member-alert" : "glyphs/whisper");
        gchar* escaped = g_markup_escape_text(query.nick.c_str(), -1);
        gtk_label_set_markup(GTK_LABEL(query.label),
                             (query.unread ? std::string("<b>") + escaped + "</b>" : std::string(escaped)).c_str());
        g_free(escaped);
    }
    Query* openQuery(const std::string& nick, bool show) {
        if (nick.empty() || nick[0] == '#') return nullptr;
        int at = queryAt(nick);
        if (at < 0) {
            if (queries.size() >= 100) return nullptr;
            auto query = std::make_unique<Query>();
            query->nick = nick;
            query->view = newTextWindow();
            watchNames(query->view);
            query->page = gtk_scrolled_window_new();
            gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(query->page), query->view);
            GtkWidget* tab = tabLabel("glyphs/whisper", nick.c_str());
            query->label = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(tab), "label"));
            query->close = gtk_button_new_from_icon_name("window-close-symbolic");
            gtk_button_set_has_frame(GTK_BUTTON(query->close), FALSE);
            gtk_widget_set_tooltip_text(query->close, "Close this query");
            g_object_set_data(G_OBJECT(query->close), "page", query->page);
            g_signal_connect(query->close, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer self) {
                static_cast<ChatWindow*>(self)->closeQuery(
                    static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(button), "page")));
            }), this);
            gtk_box_append(GTK_BOX(tab), query->close);
            gtk_notebook_append_page(GTK_NOTEBOOK(tabs), query->page, tab);
            queries.push_back(std::move(query));
            at = int(queries.size() - 1);
        } else if (queries[size_t(at)]->nick != nick) {
            queries[size_t(at)]->nick = nick;  // as they write it now
            updateQueryTab(*queries[size_t(at)]);
        }
        Query* query = queries[size_t(at)].get();
        if (show) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), gtk_notebook_page_num(GTK_NOTEBOOK(tabs), query->page));
            query->unread = false;
            updateQueryTab(*query);
            gtk_widget_grab_focus(input);
        }
        return query;
    }
    void closeQuery(GtkWidget* page) {
        for (size_t i = 0; i < queries.size(); ++i) {
            if (queries[i]->page != page) continue;
            const bool front = shownPage() == page;
            queries.erase(queries.begin() + std::ptrdiff_t(i));
            gtk_notebook_remove_page(GTK_NOTEBOOK(tabs), gtk_notebook_page_num(GTK_NOTEBOOK(tabs), page));
            if (front) activateRoom(active, true);
            return;
        }
    }
    // Window > Query: a query window with the chosen member, or whoever you name.
    void askQuery() {
        askText("Query", "Open a query window with:", selectedMember(), [this](const std::string& nick) {
            if (!nick.empty()) openQuery(nick.substr(0, nick.find(' ')), true);
        });
    }
    // A private line, in its query window; theirs does not take the front.
    void privateLine(const std::string& nick, const std::string& text, bool action, bool mine) {
        if (nick.empty()) return;
        Query* query = openQuery(nick, false);
        const std::string me = session ? session->nick() : std::string();
        chatLine(query ? query->view : statusView, mine ? me : nick, text, action, mine, {});
        if (query && !mine && shownPage() != query->page) {
            query->unread = true;
            updateQueryTab(*query);
        }
    }
    // What you type in a query window.
    bool sendQuery(const std::string& nick, const std::string& text, bool action) {
        if (!online()) { eventLine(statusView, "alert", "* Not connected: not sent"); return false; }
        if (text.find_first_of("\r\n") != std::string::npos) return false;
        session->sendPrivate(nick, action ? "\001ACTION " + text + "\001" : text);
        privateLine(nick, text, action, true);
        return true;
    }
    // "[12:34] <@nick> text" or "[12:34] * nick does", with rank the sender's
    // status in that room. text carries its IRC formatting codes.
    void chatLine(GtkWidget* view, const std::string& nick, std::string text, bool action, bool mine, const std::string& rank) {
        if (text.rfind("(#", 0) == 0)
            if (const auto end = text.find(") "); end != std::string::npos) text.erase(0, end + 2);
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        GtkTextIter end;
        startLine(buffer, &end);
        insertChat(buffer, &end, clockNow(), rank, nick, text, action, !mine && mentionsMe(text));
        scrollToEnd(view);
    }
    // One event line; a leading "* " is the classic theme's star. sign sits in
    // the nick column; classicOnly is what only the classic theme says first.
    void eventLine(GtkWidget* view, const char* colour, std::string text, const char* sign = nullptr,
                   const std::string& classicOnly = {}) {
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
        GtkTextIter end;
        startLine(buffer, &end);
        const std::string kind = colour ? colour : "";
        insertTime(buffer, &end, clockNow());
        const bool starred = text.rfind("* ", 0) == 0;
        if (starred) text.erase(0, 2);
        if (!sign) sign = kind == "alert" ? "!" : kind == "notice" ? "-!-" : kind == "own" ? "›" : "--";
        const std::string mark = sign;
        const int column = gtk_text_iter_get_offset(&end);
        insertTagged(buffer, &end, "\t", nullptr);
        insertTagged(buffer, &end, mark,
                     kind == "notice" ? "notice" : mark == "→" ? "join" : mark == "←" ? "leave" :
                     mark == "✕" || mark == "!" ? "alert" : mark == "--" ? "accent" : "muted");
        insertTagged(buffer, &end, "\t", nullptr);
        tagFrom(buffer, column, &end, "m");
        if (starred) insertTagged(buffer, &end, "* ", "c");
        insertTagged(buffer, &end, classicOnly, "c");
        insertText(buffer, &end, text, colour);
        scrollToEnd(view);
    }
    // Lines end with a newline once written; old ones go once there are many.
    static void startLine(GtkTextBuffer* buffer, GtkTextIter* end) {
        if (gtk_text_buffer_get_line_count(buffer) > 5000) {
            GtkTextIter from, to;
            gtk_text_buffer_get_start_iter(buffer, &from);
            gtk_text_buffer_get_iter_at_line(buffer, &to, 1000);
            gtk_text_buffer_delete(buffer, &from, &to);
        }
        gtk_text_buffer_get_end_iter(buffer, end);
        if (!gtk_text_iter_starts_line(end)) gtk_text_buffer_insert(buffer, end, "\n", 1);
    }
    // Event lines from the session, each in its window, as mIRC does.
    void echoed(const IrcSession::Events::Echo& e) {
        using Where = IrcSession::Events::Echo::Where;
        using Kind = IrcSession::Events::Echo::Kind;
        const char* colour = nullptr;
        switch (e.kind) {
        case Kind::join: case Kind::part: case Kind::nick: case Kind::mode: case Kind::kick:
        case Kind::topic: case Kind::invite: colour = "event"; break;
        case Kind::quit: colour = "quit"; break;
        case Kind::notice: colour = "notice"; break;
        case Kind::ctcp: case Kind::error: colour = "alert"; break;
        case Kind::info: colour = "info"; break;
        case Kind::whois: case Kind::motd: break;
        }
        std::string text = e.text, from, column;
        if (e.kind == Kind::notice) {
            // The sender moves into the nick column; classic says it in full.
            from = e.where == Where::room ? "-" + e.who + ":" + e.target + "- " : "-" + e.who + "- ";
            std::string who = e.who;
            if (g_utf8_validate(who.c_str(), gssize(who.size()), nullptr) && characters(who) > size_t(kNickWidth - 2))
                who = firstCharacters(who, size_t(kNickWidth - 3)) + "…";
            column = "-" + who + "-";
        } else if (e.kind != Kind::motd && e.kind != Kind::ctcp)
            text = "* " + text;
        const char* sign = column.empty() ? nullptr : column.c_str();
        if (e.kind == Kind::join) sign = "→";
        else if (e.kind == Kind::part || e.kind == Kind::quit) sign = "←";
        else if (e.kind == Kind::kick) sign = "✕";
        switch (e.where) {
        case Where::status:
            eventLine(statusView, colour, text, sign, from);
            gtk_label_set_text(GTK_LABEL(statusLabel), engine->plainText(e.text).c_str());
            break;
        case Where::active:
            eventLine(frontText(), colour, text, sign, from);
            break;
        case Where::room: {
            const int at = roomAt(e.target);
            if (at < 0) return;
            eventLine(rooms[size_t(at)]->text, colour, text, sign, from);
            touched(*rooms[size_t(at)]);
            break;
        }
        case Where::query: {
            const int at = queryAt(e.target);
            if (at >= 0) eventLine(queries[size_t(at)]->view, colour, text, sign, from);
            break;
        }
        }
    }
    // Right-click a name in a text window for the person's menu; double-click
    // it for a query window.
    void watchNames(GtkWidget* view) {
        GtkGesture* click = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
        g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick* gesture, int presses, double x, double y, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            GtkWidget* view = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
            const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
            const std::string nick = nameAt(view, x, y);
            if (nick.empty()) return;
            if (button == GDK_BUTTON_SECONDARY) w->popupPerson(view, nick, x, y);
            else if (button == GDK_BUTTON_PRIMARY && presses == 2) w->openQuery(nick, true);
            else return;
            gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        }), this);
        gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(click));
    }

    // --- Format: mIRC formatting codes in what you type.
    void insertFormat(const std::string& code, bool wrap) {
        int start = 0, end = 0;
        GtkEditable* editable = GTK_EDITABLE(input);
        if (wrap && gtk_editable_get_selection_bounds(editable, &start, &end) && end > start) {
            int at = end;
            gtk_editable_insert_text(editable, code.c_str(), -1, &at);
            at = start;
            gtk_editable_insert_text(editable, code.c_str(), -1, &at);
            gtk_editable_select_region(editable, start + 1, end + 1);
        } else {
            int at = gtk_editable_get_position(editable);
            gtk_editable_insert_text(editable, code.c_str(), -1, &at);
            gtk_editable_set_position(editable, at);
        }
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(input));
    }
    void format(const std::string& what) {
        if (what == "bold") insertFormat("\x02", true);
        else if (what == "italic") insertFormat("\x1d", true);
        else if (what == "underline") insertFormat("\x1f", true);
        else if (what == "clear") {
            // Plain again from here on, or the selection without its codes.
            int start = 0, end = 0;
            GtkEditable* editable = GTK_EDITABLE(input);
            if (gtk_editable_get_selection_bounds(editable, &start, &end) && end > start) {
                char* chosen = gtk_editable_get_chars(editable, start, end);
                const std::string plain = engine->plainText(chosen ? chosen : "");
                g_free(chosen);
                gtk_editable_delete_text(editable, start, end);
                int at = start;
                gtk_editable_insert_text(editable, plain.c_str(), -1, &at);
                gtk_entry_grab_focus_without_selecting(GTK_ENTRY(input));
            } else {
                insertFormat("\x0f", false);
            }
        }
    }
    void showTextColor() {
        struct Swatch { int code; const char* name; double r, g, b; };
        static const Swatch kColors[] = {
            {0, "White", 1, 1, 1}, {1, "Black", 0, 0, 0}, {2, "Navy", 0, 0, .5}, {3, "Green", 0, .58, 0},
            {4, "Red", 1, 0, 0}, {5, "Brown", .5, 0, 0}, {6, "Purple", .61, 0, .61}, {7, "Orange", .99, .5, 0},
            {8, "Yellow", 1, 1, 0}, {9, "Light Green", 0, .99, 0}, {10, "Teal", 0, .58, .58}, {11, "Cyan", 0, 1, 1},
            {12, "Blue", 0, 0, .99}, {13, "Pink", 1, 0, 1}, {14, "Grey", .5, .5, .5}, {15, "Light Grey", .82, .82, .82}};
        GtkWidget* dialog = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(dialog), "Text Color");
        gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
        gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
        gtk_window_set_resizable(GTK_WINDOW(dialog), FALSE);
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 4);
        gtk_widget_set_margin_start(grid, 10);
        gtk_widget_set_margin_end(grid, 10);
        gtk_widget_set_margin_top(grid, 10);
        gtk_widget_set_margin_bottom(grid, 10);
        g_object_set_data(G_OBJECT(dialog), "chat", this);
        for (int i = 0; i < 16; ++i) {
            const auto& color = kColors[i];
            GtkWidget* swatch = gtk_drawing_area_new();
            gtk_widget_set_size_request(swatch, 28, 20);
            gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(swatch), +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer data) {
                const auto* c = static_cast<const Swatch*>(data);
                cairo_set_source_rgb(cr, c->r, c->g, c->b);
                cairo_rectangle(cr, 0.5, 0.5, w - 1, h - 1);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, 0, 0, 0, 0.4);
                cairo_set_line_width(cr, 1);
                cairo_stroke(cr);
            }, const_cast<void*>(static_cast<const void*>(&color)), nullptr);
            GtkWidget* button = gtk_button_new();
            gtk_button_set_child(GTK_BUTTON(button), swatch);
            gtk_widget_set_tooltip_text(button, color.name);
            g_object_set_data(G_OBJECT(button), "code", GINT_TO_POINTER(color.code));
            g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer dialog) {
                auto* w = static_cast<ChatWindow*>(g_object_get_data(G_OBJECT(dialog), "chat"));
                char code[4];
                std::snprintf(code, sizeof code, "%02d", GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "code")));
                gtk_window_destroy(GTK_WINDOW(dialog));
                w->insertFormat(std::string("\x03") + code, false);
            }), dialog);
            gtk_grid_attach(GTK_GRID(grid), button, i % 8, i / 8, 1, 1);
        }
        gtk_window_set_child(GTK_WINDOW(dialog), grid);
        gtk_window_present(GTK_WINDOW(dialog));
    }

    // --- View > Comic Font.
    std::string fontFamily = configString("view", "font-family");
    double fontPoints = std::atof(configString("view", "font-size", "0").c_str());
    void setComicFont(const std::string& family, double points) {
        if (family.empty() || !(points >= 6 && points <= 72)) return;
        fontFamily = family;
        fontPoints = points;
        forEachEngine([&](ComicEngine& art) { art.setComicFont(family, points); });
        setConfigString("view", "font-family", family);
        setConfigString("view", "font-size", std::to_string(points));
        pageDirty = true;
    }
    void chooseComicFont() {
        GtkFontDialog* dialog = gtk_font_dialog_new();
        gtk_font_dialog_set_title(dialog, "Comic Font");
        PangoFontDescription* initial = pango_font_description_new();
        pango_font_description_set_family(initial, engine->comicFontFamily().c_str());
        pango_font_description_set_size(initial, int(engine->comicFontPoints() * PANGO_SCALE));
        struct Pick { std::shared_ptr<bool> alive; ChatWindow* window; };
        gtk_font_dialog_choose_font(dialog, GTK_WINDOW(window), initial, nullptr,
            +[](GObject* source, GAsyncResult* result, gpointer data) {
                std::unique_ptr<Pick> pick(static_cast<Pick*>(data));
                PangoFontDescription* chosen = gtk_font_dialog_choose_font_finish(GTK_FONT_DIALOG(source), result, nullptr);
                if (!chosen) return;
                const char* family = pango_font_description_get_family(chosen);
                double points = pango_font_description_get_size(chosen) / double(PANGO_SCALE);
                if (pango_font_description_get_size_is_absolute(chosen)) points *= 0.75;  // pixels at 96 dpi
                if (*pick->alive && family) pick->window->setComicFont(family, points);
                pango_font_description_free(chosen);
            }, new Pick{alive, this});
        pango_font_description_free(initial);
        g_object_unref(dialog);
    }

    // --- File > Save Comic as PDF and Print Comic: the whole page of the
    // room in front, at twice screen resolution, over as many sheets as it
    // takes.
    bool printComic(const std::string& exportTo = {}) {
        engine->setViewport(std::max(pageWidth, 720), std::max(pageHeightSeen, 480), 2);
        struct Job { Image image; double slice = 0; };
        auto* job = new Job{engine->renderPage()};
        pageWidth = 0;  // the next idle lays the screen out again
        pageDirty = true;
        if (job->image.empty() || job->image.width <= 0) {
            delete job;
            appendStatus("There is no comic to print yet");
            return false;
        }
        GtkPrintOperation* op = gtk_print_operation_new();
        gtk_print_operation_set_job_name(op, "Comic Chat");
        gtk_print_operation_set_unit(op, GTK_UNIT_POINTS);
        g_object_set_data_full(G_OBJECT(op), "job", job, +[](gpointer p) { delete static_cast<Job*>(p); });
        g_signal_connect(op, "begin-print", G_CALLBACK(+[](GtkPrintOperation* op, GtkPrintContext* context, gpointer data) {
            auto* job = static_cast<Job*>(data);
            const double scale = gtk_print_context_get_width(context) / job->image.width;
            job->slice = gtk_print_context_get_height(context) / scale;  // picture pixels on one sheet
            gtk_print_operation_set_n_pages(op, std::max(1, int(std::ceil(job->image.height / job->slice))));
        }), job);
        g_signal_connect(op, "draw-page", G_CALLBACK(+[](GtkPrintOperation*, GtkPrintContext* context, int sheet, gpointer data) {
            auto* job = static_cast<Job*>(data);
            cairo_t* cr = gtk_print_context_get_cairo_context(context);
            const double scale = gtk_print_context_get_width(context) / job->image.width;
            cairo_surface_t* picture = cairo_image_surface_create_for_data(
                reinterpret_cast<unsigned char*>(job->image.pixels.data()), CAIRO_FORMAT_ARGB32,
                job->image.width, job->image.height, job->image.width * 4);
            cairo_save(cr);
            cairo_rectangle(cr, 0, 0, gtk_print_context_get_width(context), job->slice * scale);
            cairo_clip(cr);
            cairo_scale(cr, scale, scale);
            cairo_set_source_surface(cr, picture, 0, -sheet * job->slice);
            cairo_paint(cr);
            cairo_restore(cr);
            cairo_surface_destroy(picture);
        }), job);
        GError* error = nullptr;
        GtkPrintOperationResult result;
        if (!exportTo.empty()) {
            gtk_print_operation_set_export_filename(op, exportTo.c_str());
            result = gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_EXPORT, GTK_WINDOW(window), &error);
        } else {
            result = gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, GTK_WINDOW(window), &error);
        }
        if (result == GTK_PRINT_OPERATION_RESULT_ERROR)
            appendStatus(std::string("Could not print the comic: ") + (error ? error->message : "unknown error"));
        else if (result == GTK_PRINT_OPERATION_RESULT_APPLY && !exportTo.empty())
            appendStatus("Saved the comic to " + exportTo);
        g_clear_error(&error);
        g_object_unref(op);
        return result == GTK_PRINT_OPERATION_RESULT_APPLY;
    }
    void saveComicPdf() {
        GtkFileDialog* dialog = gtk_file_dialog_new();
        gtk_file_dialog_set_title(dialog, "Save Comic as PDF");
        std::string name = inRoom() ? session->channel() : std::string("comic");
        for (char& c : name) if (c == '#' || c == '/' || c == '\\' || c == ':') c = '_';
        gtk_file_dialog_set_initial_name(dialog, (name + ".pdf").c_str());
        struct Save { std::shared_ptr<bool> alive; ChatWindow* window; };
        gtk_file_dialog_save(dialog, GTK_WINDOW(window), nullptr, +[](GObject* source, GAsyncResult* result, gpointer data) {
            std::unique_ptr<Save> save(static_cast<Save*>(data));
            GFile* file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, nullptr);
            if (!file) return;
            if (char* path = g_file_get_path(file)) {
                if (*save->alive) save->window->printComic(path);
                g_free(path);
            }
            g_object_unref(file);
        }, new Save{alive, this});
        g_object_unref(dialog);
    }

    // --- View > Member List and Status Bar.
    GtkWidget *memberPane = nullptr, *statusBox = nullptr;
    void showPart(const char* action, const char* key, GtkWidget* part, bool shown) {
        if (GAction* a = g_action_map_lookup_action(G_ACTION_MAP(window), action))
            g_simple_action_set_state(G_SIMPLE_ACTION(a), g_variant_new_boolean(shown));
        if (part) gtk_widget_set_visible(part, shown);
        setConfigString("view", key, shown ? "1" : "0");
    }

    // --- Favorites > Clear Favorites.
    void clearFavorites() {
        if (loadServers("favorites").empty()) { appendStatus("You have no favorites"); return; }
        GtkAlertDialog* dialog = gtk_alert_dialog_new("Clear all your favorites?");
        gtk_alert_dialog_set_detail(dialog, "The saved servers and rooms under Favorites are removed. Your server list stays.");
        const char* buttons[] = {"Cancel", "Clear Favorites", nullptr};
        gtk_alert_dialog_set_buttons(dialog, buttons);
        gtk_alert_dialog_set_cancel_button(dialog, 0);
        gtk_alert_dialog_set_default_button(dialog, 0);
        struct Ask { std::shared_ptr<bool> alive; ChatWindow* window; };
        gtk_alert_dialog_choose(dialog, GTK_WINDOW(window), nullptr, +[](GObject* source, GAsyncResult* result, gpointer data) {
            std::unique_ptr<Ask> ask(static_cast<Ask*>(data));
            if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, nullptr) != 1) return;
            saveServers({}, "favorites");
            if (*ask->alive) ask->window->appendStatus("Cleared your favorites");
        }, new Ask{alive, this});
        g_object_unref(dialog);
    }

private:
    GtkApplication* app;
    // A room on this connection: its own comic page and transcript in a tab.
    // There is always one; before you join anywhere it is the empty "Room" tab.
    struct Room {
        std::string name, topic, topicBy;
        std::unique_ptr<ComicEngine> engine;
        GtkWidget *box = nullptr, *topicLabel = nullptr, *topicByLabel = nullptr, *stack = nullptr, *picture = nullptr, *scroll = nullptr, *text = nullptr, *label = nullptr, *close = nullptr;
        bool stick = true, unread = false;
        // Transcript lines with a msgid, for replies, reactions and edits:
        // a mark at the start of each line lets it be written again.
        struct Line {
            std::string id, stamp, who, rank, text, quote;
            bool action = false, edited = false, removed = false;
            std::map<std::string, std::set<std::string>> reactions;  // emoji -> folded nicks
            GtkTextMark* mark = nullptr;
        };
        std::map<std::string, Line> lines;
        std::deque<std::string> lineOrder;
    };
    std::vector<std::unique_ptr<Room>> rooms;
    size_t active = 0;
    bool switchingTabs = false;
    int panelColumns = 0, panelSize = 1;
    bool darkPage = false;
    // The room in front, and its engine and widgets.
    ComicEngine* engine = nullptr;
    GtkWidget *tabs = nullptr, *roomStack = nullptr, *page = nullptr, *pageScroll = nullptr;
    GtkWidget *statusView = nullptr, *roomView = nullptr, *input = nullptr;
    GtkWidget *memberList = nullptr, *preview = nullptr, *wheel = nullptr, *previewBox = nullptr;
    GtkWidget *statusLabel = nullptr, *tlsLabel = nullptr, *membersLabel = nullptr, *lagLabel = nullptr, *statusTabLabel = nullptr;
    GtkWidget *callButton = nullptr, *callSeparator = nullptr;
    guint tick = 0;
    guint statusResetSource = 0;
    bool pageDirty = true, textMode = false;
    GtkWidget *split = nullptr, *nickLabel = nullptr;
    std::vector<GtkWidget*> balloons;  // the comic room's own: a rule, Think, Whisper, Action
    int pageWidth = 0, pageHeightSeen = 0;
    int emotion = -1;
    SpeechMode mode = SpeechMode::say;

    // Connection.
    std::unique_ptr<IrcSession> session;
    comic_flood::Guard flood;     // flood protection; ignores outlast a connection
    // Scripts: mIRC scripts run inside, Python, JavaScript, Java and Rust ones
    // as their own processes. They outlast a connection too.
    ScriptHost scriptHost;
    std::unique_ptr<comic_script::Manager> scripts;
    struct ScriptDlgEntry {
        GtkWidget* window = nullptr;
        std::map<int, GtkWidget*> widgets;
        std::map<int, std::string> kinds;
        std::map<int, std::vector<std::string>> items;
        comic_script::DialogCallback callback;
        bool closingFromHost = false;
    };
    std::map<std::string, std::unique_ptr<ScriptDlgEntry>> scriptDialogs;
    bool openScriptDialog(const comic_script::DialogSpec& spec, comic_script::DialogCallback cb) {
        closeScriptDialog(spec.name);
        auto entry = std::make_unique<ScriptDlgEntry>();
        entry->callback = std::move(cb);
        const double sx = spec.pixels ? 1.0 : 1.75;
        const double sy = spec.pixels ? 1.0 : 1.75;
        GtkWidget* dlg = gtk_window_new();
        gtk_window_set_title(GTK_WINDOW(dlg), (spec.title.empty() ? spec.name : spec.title).c_str());
        gtk_window_set_transient_for(GTK_WINDOW(dlg), GTK_WINDOW(window));
        gtk_window_set_default_size(GTK_WINDOW(dlg), std::max(160, int(spec.w * sx)), std::max(90, int(spec.h * sy)));
        GtkWidget* fixed = gtk_fixed_new();
        gtk_window_set_child(GTK_WINDOW(dlg), fixed);
        ScriptDlgEntry* raw = entry.get();
        for (const auto& c : spec.controls) {
            GtkWidget* w = nullptr;
            if (c.kind == "text") w = gtk_label_new(c.text.c_str());
            else if (c.kind == "edit") {
                w = (c.style.find("pass") != std::string::npos) ? gtk_password_entry_new() : gtk_entry_new();
                gtk_editable_set_text(GTK_EDITABLE(w), c.text.c_str());
                g_object_set_data(G_OBJECT(w), "cid", GINT_TO_POINTER(c.id));
                g_signal_connect(w, "changed", G_CALLBACK(+[](GtkEditable* ed, gpointer p) {
                    auto* e = static_cast<ScriptDlgEntry*>(p);
                    if (e->callback)
                        e->callback("edit", GPOINTER_TO_INT(g_object_get_data(G_OBJECT(ed), "cid")),
                                    gtk_editable_get_text(ed), false, -1);
                }), raw);
            } else if (c.kind == "button") {
                w = gtk_button_new_with_label(c.text.c_str());
                g_object_set_data(G_OBJECT(w), "cid", GINT_TO_POINTER(c.id));
                g_signal_connect(w, "clicked", G_CALLBACK(+[](GtkButton* btn, gpointer p) {
                    auto* e = static_cast<ScriptDlgEntry*>(p);
                    if (e->callback) {
                        const char* lbl = gtk_button_get_label(btn);
                        e->callback("sclick", GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "cid")),
                                    lbl ? lbl : "", false, -1);
                    }
                }), raw);
            } else if (c.kind == "check" || c.kind == "radio") {
                w = gtk_check_button_new_with_label(c.text.c_str());
                gtk_check_button_set_active(GTK_CHECK_BUTTON(w), c.checked);
                g_object_set_data(G_OBJECT(w), "cid", GINT_TO_POINTER(c.id));
                g_signal_connect(w, "toggled", G_CALLBACK(+[](GtkCheckButton* cbw, gpointer p) {
                    auto* e = static_cast<ScriptDlgEntry*>(p);
                    if (e->callback) {
                        const char* lbl = gtk_check_button_get_label(cbw);
                        e->callback("sclick", GPOINTER_TO_INT(g_object_get_data(G_OBJECT(cbw), "cid")),
                                    lbl ? lbl : "", gtk_check_button_get_active(cbw), -1);
                    }
                }), raw);
            } else if (c.kind == "combo") {
                std::vector<const char*> strs;
                for (const auto& s : c.items) strs.push_back(s.c_str());
                strs.push_back(nullptr);
                w = gtk_drop_down_new_from_strings(strs.data());
                if (c.selected >= 0 && size_t(c.selected) < c.items.size())
                    gtk_drop_down_set_selected(GTK_DROP_DOWN(w), guint(c.selected));
                raw->items[c.id] = c.items;
            } else if (c.kind == "list") {
                GtkWidget* lb = gtk_list_box_new();
                for (const auto& s : c.items) gtk_list_box_append(GTK_LIST_BOX(lb), leftLabel(s.c_str()));
                w = gtk_scrolled_window_new();
                gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(w), lb);
                raw->items[c.id] = c.items;
            } else if (c.kind == "box") {
                w = gtk_frame_new(c.text.c_str());
            }
            if (!w) continue;
            gtk_widget_set_size_request(w, std::max(24, int(c.w * sx)), std::max(18, int(c.h * sy)));
            gtk_widget_set_sensitive(w, c.enabled);
            gtk_widget_set_visible(w, c.visible);
            gtk_fixed_put(GTK_FIXED(fixed), w, c.x * sx, c.y * sy);
            raw->widgets[c.id] = w;
            raw->kinds[c.id] = c.kind;
        }
        entry->window = dlg;
        g_object_set_data_full(G_OBJECT(dlg), "dname", g_strdup(spec.name.c_str()), g_free);
        g_signal_connect(dlg, "destroy", G_CALLBACK(+[](GtkWidget* win, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            const std::string name = static_cast<const char*>(g_object_get_data(G_OBJECT(win), "dname"));
            auto it = w->scriptDialogs.find(name);
            if (it == w->scriptDialogs.end()) return;
            auto cb = it->second->closingFromHost ? comic_script::DialogCallback{} : it->second->callback;
            w->scriptDialogs.erase(it);
            if (cb) cb("close", 0, {}, false, -1);
        }), this);
        scriptDialogs[spec.name] = std::move(entry);
        gtk_window_present(GTK_WINDOW(dlg));
        return true;
    }
    void updateScriptDialog(const std::string& name, const comic_script::DialogControl& c) {
        auto it = scriptDialogs.find(name);
        if (it == scriptDialogs.end()) return;
        auto wit = it->second->widgets.find(c.id);
        if (wit == it->second->widgets.end()) return;
        GtkWidget* w = wit->second;
        const std::string& kind = it->second->kinds[c.id];
        gtk_widget_set_sensitive(w, c.enabled);
        gtk_widget_set_visible(w, c.visible);
        if (kind == "text") gtk_label_set_text(GTK_LABEL(w), c.text.c_str());
        else if (kind == "edit") gtk_editable_set_text(GTK_EDITABLE(w), c.text.c_str());
        else if (kind == "button") gtk_button_set_label(GTK_BUTTON(w), c.text.c_str());
        else if (kind == "check" || kind == "radio") gtk_check_button_set_active(GTK_CHECK_BUTTON(w), c.checked);
    }
    void closeScriptDialog(const std::string& name) {
        auto it = scriptDialogs.find(name);
        if (it == scriptDialogs.end()) return;
        it->second->closingFromHost = true;
        GtkWidget* win = it->second->window;
        scriptDialogs.erase(it);
        if (win) gtk_window_destroy(GTK_WINDOW(win));
    }
    bool promptScript(const comic_script::PromptSpec& spec, comic_script::PromptResult& res) {
        GtkWidget* dlg = modalWindow(window, (spec.title.empty() ? "Script Input" : spec.title).c_str(), 360, -1);
        GtkWidget* box = paddedBox(dlg);
        gtk_box_append(GTK_BOX(box), leftLabel(spec.prompt.c_str()));
        GtkWidget* entry = nullptr;
        if (spec.edit || spec.password) {
            entry = spec.password ? gtk_password_entry_new() : gtk_entry_new();
            gtk_editable_set_text(GTK_EDITABLE(entry), spec.initial.c_str());
            gtk_box_append(GTK_BOX(box), entry);
        }
        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(row, GTK_ALIGN_END);
        struct Outcome { bool done = false; int code = 0; };
        Outcome out;
        auto btn = [&](const char* lbl, int code) {
            GtkWidget* b = gtk_button_new_with_label(lbl);
            g_object_set_data(G_OBJECT(b), "code", GINT_TO_POINTER(code));
            g_signal_connect(b, "clicked", G_CALLBACK(+[](GtkButton* bt, gpointer p) {
                auto* o = static_cast<Outcome*>(p);
                o->code = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(bt), "code"));
                o->done = true;
            }), &out);
            gtk_box_append(GTK_BOX(row), b);
        };
        if (spec.yesNoCancel) { btn("Cancel", -1); btn("No", 0); btn("Yes", 1); }
        else if (spec.yesNo) { btn("No", 0); btn("Yes", 1); }
        else if (spec.okCancel || spec.edit || spec.password) { btn("Cancel", -1); btn("OK", 1); }
        else { btn("OK", 1); }
        gtk_box_append(GTK_BOX(box), row);
        g_signal_connect(dlg, "close-request", G_CALLBACK(+[](GtkWindow*, gpointer p) -> gboolean {
            auto* o = static_cast<Outcome*>(p);
            o->code = -1;
            o->done = true;
            return TRUE;
        }), &out);
        gtk_window_present(GTK_WINDOW(dlg));
        while (!out.done) g_main_context_iteration(nullptr, TRUE);
        if (entry && out.code == 1) res.text = gtk_editable_get_text(GTK_EDITABLE(entry));
        res.accepted = (out.code == 1);
        res.cancelled = (out.code == -1);
        gtk_window_destroy(GTK_WINDOW(dlg));
        return true;
    }
    void startScripts() {
        scriptHost.toolkit = "GTK " + std::to_string(gtk_get_major_version()) + "." + std::to_string(gtk_get_minor_version());
        scriptHost.show = [this](const std::string& line) { appendStatus(line); };
        scriptHost.run = [this](const std::string& line) { return ownCommand(line); };
        scriptHost.roomMembers = [this] { return engine->members(); };
        scriptHost.roomTopic = [this](const std::string&) { return current().topic; };
        scriptHost.promptFn = [this](const comic_script::PromptSpec& s, comic_script::PromptResult& r) {
            return promptScript(s, r);
        };
        scriptHost.openDialogFn = [this](const comic_script::DialogSpec& s, comic_script::DialogCallback cb) {
            return openScriptDialog(s, std::move(cb));
        };
        scriptHost.updateDialogFn = [this](const std::string& n, const comic_script::DialogControl& c) {
            updateScriptDialog(n, c);
        };
        scriptHost.closeDialogFn = [this](const std::string& n) { closeScriptDialog(n); };
        const char* folder = g_getenv("COMIC_CHAT_SCRIPTS_DIR");
        scripts = std::make_unique<comic_script::Manager>(
            scriptHost, folder && *folder ? std::string(folder) : std::string(g_get_user_data_dir()) + "/comic-chat/scripts");
        scripts->start();
        refreshScriptCommands();
    }
    // Flood settings are one line in gtk.ini; before there was one, only on or off.
    void loadFlood() {
        const std::string saved = configString("chat", "flood", "");
        if (!saved.empty()) {
            flood.settings() = comic_flood::load(saved);
        } else {
            flood.settings() = {};
            flood.settings().enabled = configString("chat", "flood-protection", "on") != "off";
        }
    }
    void saveFlood() { setConfigString("chat", "flood", comic_flood::save(flood.settings())); }
    static std::string lowered(std::string text) {
        for (char& c : text) c = char(g_ascii_tolower(c));
        return text;
    }
    // The window's own commands, for scripts: false when it has no such command.
    bool ownCommand(const std::string& line) {
        if (line.size() < 2 || line[0] != '/') return false;
        const auto space = line.find(' ');
        const std::string verb = lowered(line.substr(1, space == std::string::npos ? std::string::npos : space - 1));
        const std::string rest = space == std::string::npos ? std::string() : line.substr(space + 1);
        if (comic_sysinfo::isCommand(verb)) { systemInfo(verb, rest); return true; }
        if (comic_flood::isCommand(verb)) {
            for (const auto& reply : comic_flood::command(flood, verb, rest)) appendStatus(reply);
            saveFlood();
            return true;
        }
        if (!session || !session->registered()) return false;
        if (verb == "join" && !rest.empty()) { joinRoom(rest); return true; }
        if (verb == "part" || verb == "leave") { session->part(rest.substr(0, rest.find(' '))); return true; }
        return false;
    }
    GSocketClient* client = nullptr;
    GSocketConnection* connection = nullptr;
    GCancellable* cancel = nullptr;
    std::deque<std::string> outgoing;
    bool writing = false;
    SavedServer server;

    // --- layout
    GtkWidget* toolButton(const char* glyph, const char* tip, const char* action) {
        GtkWidget* button = gtk_button_new();
        gtk_button_set_child(GTK_BUTTON(button), glyphImage(*engine, glyph, 24));
        gtk_button_set_has_frame(GTK_BUTTON(button), FALSE);
        gtk_widget_set_tooltip_text(button, tip);
        gtk_actionable_set_detailed_action_name(GTK_ACTIONABLE(button), action);
        GtkEventController* motion = gtk_event_controller_motion_new();
        g_object_set_data_full(G_OBJECT(button), "cc-hint", g_strdup(tip), g_free);
        g_signal_connect(motion, "enter", G_CALLBACK(+[](GtkEventControllerMotion* ctrl, double, double, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            GtkWidget* btn = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(ctrl));
            const auto* hint = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "cc-hint"));
            if (hint && w->statusLabel) gtk_label_set_text(GTK_LABEL(w->statusLabel), hint);
        }), this);
        g_signal_connect(motion, "leave", G_CALLBACK(+[](GtkEventControllerMotion*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (!w->statusResetSource && w->statusLabel) w->updateStatusText();
        }), this);
        gtk_widget_add_controller(button, motion);
        return button;
    }
    GtkWidget* makeToolbar() {
        GtkWidget* bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
        gtk_widget_add_css_class(bar, "toolbar");
        auto add = [&](const char* glyph, const char* tip, const char* action) {
            gtk_box_append(GTK_BOX(bar), toolButton(glyph, tip, action));
        };
        auto separator = [&] { gtk_box_append(GTK_BOX(bar), gtk_separator_new(GTK_ORIENTATION_VERTICAL)); };
        add("icons/notif", "Connect — Choose an IRC server and connect", "win.connect");
        add("glyphs/unplug", "Disconnect — Close the current server connection", "win.disconnect");
        add("glyphs/enter", "Enter Room — Join an existing chat room", "win.join");
        add("glyphs/exit", "Leave Room — Leave the current chat room", "win.leave");
        add("glyphs/newroom", "Create Room — Create and join a new chat room", "win.create-room");
        separator();
        add("glyphs/comic", "Comic Strip — View conversation as comic strip panels", "win.comic");
        add("glyphs/textmode", "Plain Text — View conversation as a classic IRC text log", "win.text");
        separator();
        add("glyphs/rooms", "Room List — Browse chat rooms on the server", "win.room-list");
        separator();
        add("glyphs/favorites", "Favorites — Open or manage favorite chat rooms", "win.add-favorite");
        separator();
        add("glyphs/coffee", "Away from Keyboard — Mark yourself away or back", "win.away");
        add("glyphs/profile", "Whois — Look up server info for a member", "win.member::whois");
        add("glyphs/ignored", "Ignore — Mute or unmute messages from a member", "win.member::ignore");
        add("glyphs/private", "Query — Start a private chat window with a member", "win.member::query");
        callSeparator = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
        gtk_box_append(GTK_BOX(bar), callSeparator);
        callButton = toolButton("glyphs/call", "Room Call — Start or join a voice/video call in this room", "win.room-call");
        gtk_box_append(GTK_BOX(bar), callButton);
        gtk_widget_set_visible(callSeparator, FALSE);
        gtk_widget_set_visible(callButton, FALSE);
        return bar;
    }
    GtkWidget* makeConversation() {
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        tabs = gtk_notebook_new();
        gtk_widget_set_vexpand(tabs, TRUE);
        gtk_box_append(GTK_BOX(box), tabs);

        statusView = newTextWindow();
        watchNames(statusView);
        GtkWidget* statusScroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(statusScroll), statusView);
        GtkWidget* statusTab = tabLabel("glyphs/textmode", "Status");
        statusTabLabel = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(statusTab), "label"));
        gtk_notebook_append_page(GTK_NOTEBOOK(tabs), statusScroll, statusTab);

        buildRoom(*rooms[0]);
        showRoom(0);
        g_signal_connect_after(tabs, "switch-page", G_CALLBACK(+[](GtkNotebook*, GtkWidget* child, guint, gpointer self) {
            static_cast<ChatWindow*>(self)->tabSwitched(child);
        }), this);

        typingLabel = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(typingLabel), 0);
        gtk_widget_add_css_class(typingLabel, "dim-label");
        gtk_widget_add_css_class(typingLabel, "typing");
        gtk_widget_set_margin_start(typingLabel, 8);
        gtk_box_append(GTK_BOX(box), typingLabel);
        composeLabel = gtk_label_new("");
        gtk_label_set_xalign(GTK_LABEL(composeLabel), 0);
        gtk_label_set_ellipsize(GTK_LABEL(composeLabel), PANGO_ELLIPSIZE_END);
        gtk_widget_set_margin_start(composeLabel, 8);
        gtk_widget_set_visible(composeLabel, FALSE);
        gtk_box_append(GTK_BOX(box), composeLabel);

        // The same layout as the other interfaces: nickname, input, formatting,
        // then (in a comic room) a rule, think, whisper and action, and Send.
        GtkWidget* compose = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(compose, "cc-compose");
        nickLabel = gtk_label_new("");
        gtk_widget_set_margin_start(nickLabel, 4);
        gtk_widget_set_margin_end(nickLabel, 10);
        gtk_box_append(GTK_BOX(compose), nickLabel);
        input = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(input), "Type a command, such as /join #room");
        gtk_widget_set_hexpand(input, TRUE);
        gtk_widget_set_margin_end(input, 8);
        g_signal_connect(input, "activate", G_CALLBACK(+[](GtkEntry*, gpointer self) {
            static_cast<ChatWindow*>(self)->send(SpeechMode::say);
        }), this);
        g_signal_connect(input, "changed", G_CALLBACK(+[](GtkEditable*, gpointer self) {
            static_cast<ChatWindow*>(self)->updateTyping();
        }), this);
        GtkEventController* keys = gtk_event_controller_key_new();
        g_signal_connect(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint key, guint, GdkModifierType, gpointer self) -> gboolean {
            auto* w = static_cast<ChatWindow*>(self);
            if (key != GDK_KEY_Escape || (w->replyTo.empty() && w->editingId.empty())) return FALSE;
            w->cancelCompose(true);
            return TRUE;
        }), this);
        gtk_widget_add_controller(input, keys);
        gtk_box_append(GTK_BOX(compose), input);
        auto sendButton = [&](const char* glyph, const char* label, const char* tip, SpeechMode m) {
            GtkWidget* button = gtk_button_new();
            GtkWidget* inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
            gtk_widget_set_halign(inner, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(inner), glyphImage(*engine, glyph, 18));
            if (label) gtk_box_append(GTK_BOX(inner), gtk_label_new(label));
            gtk_button_set_child(GTK_BUTTON(button), inner);
            gtk_widget_set_tooltip_text(button, tip);
            gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
            g_object_set_data(G_OBJECT(button), "mode", GINT_TO_POINTER(int(m)));
            g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton* b, gpointer self) {
                static_cast<ChatWindow*>(self)->send(SpeechMode(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "mode"))));
            }), this);
            gtk_box_append(GTK_BOX(compose), button);
            return button;
        };
        for (const auto& [glyph, tip, action] : {std::array{"glyphs/bold", "Bold", "win.format::bold"},
                                                 std::array{"glyphs/italic", "Italic", "win.format::italic"},
                                                 std::array{"glyphs/underline", "Underline", "win.format::underline"},
                                                 std::array{"glyphs/palette", "Text Color", "win.text-color"}}) {
            GtkWidget* button = toolButton(glyph, tip, action);
            GtkWidget* art = glyphImage(*engine, glyph, 16);
            gtk_widget_set_halign(art, GTK_ALIGN_CENTER);  // or it grows to fill the button
            gtk_widget_set_valign(art, GTK_ALIGN_CENTER);
            gtk_button_set_child(GTK_BUTTON(button), art);
            gtk_widget_set_focus_on_click(button, FALSE);
            gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(compose), button);
        }
        GtkWidget* rule = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
        gtk_box_append(GTK_BOX(compose), rule);
        balloons = {rule, sendButton("glyphs/think", nullptr, "Think it", SpeechMode::think),
                    sendButton("icons/whisper", nullptr, "Whisper it", SpeechMode::whisper),
                    sendButton("glyphs/action", nullptr, "Do it (an action)", SpeechMode::action)};
        GtkWidget* say = sendButton("glyphs/say", "Send", "Say it (Enter)", SpeechMode::say);
        gtk_widget_add_css_class(say, "suggested-action");
        gtk_widget_set_margin_start(say, 6);
        gtk_box_append(GTK_BOX(box), compose);
        return box;
    }
    GtkWidget* tabLabel(const char* glyph, const char* text) {
        GtkWidget* box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
        GtkWidget* icon = glyphImage(*engine, glyph, 16);
        g_object_set_data(G_OBJECT(box), "icon", icon);
        gtk_box_append(GTK_BOX(box), icon);
        GtkWidget* label = gtk_label_new(text);
        g_object_set_data(G_OBJECT(box), "label", label);
        gtk_box_append(GTK_BOX(box), label);
        return box;
    }
    GtkWidget* makeMemberPane() {
        GtkWidget* pane = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
        gtk_widget_set_size_request(pane, 230, -1);
        gtk_widget_add_css_class(pane, "cc-members");
        memberList = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(memberList), GTK_SELECTION_SINGLE);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(memberList), 8);
        gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(memberList), TRUE);
        gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(memberList), FALSE);
        g_signal_connect(memberList, "child-activated", G_CALLBACK(+[](GtkFlowBox*, GtkFlowBoxChild* child, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            const std::string nick = nickOf(child);
            if (!nick.empty() && w->session && g_ascii_strcasecmp(nick.c_str(), w->session->nick().c_str()) != 0)
                w->openQuery(nick, true);
        }), this);
        gtk_widget_set_valign(memberList, GTK_ALIGN_START);
        GtkGesture* secondary = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(secondary), GDK_BUTTON_SECONDARY);
        g_signal_connect(secondary, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer self) {
            static_cast<ChatWindow*>(self)->memberMenu(x, y);
        }), this);
        gtk_widget_add_controller(memberList, GTK_EVENT_CONTROLLER(secondary));
        GtkWidget* memberScroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(memberScroll), memberList);
        gtk_widget_set_size_request(memberScroll, -1, 220);
        gtk_paned_set_start_child(GTK_PANED(pane), memberScroll);

        GtkWidget* lower = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        preview = gtk_picture_new();
        gtk_picture_set_can_shrink(GTK_PICTURE(preview), TRUE);
        gtk_widget_set_size_request(preview, -1, 220);
        gtk_widget_set_vexpand(preview, TRUE);
        gtk_widget_set_tooltip_text(preview, "Your character");
        gtk_box_append(GTK_BOX(lower), preview);
        wheel = gtk_drawing_area_new();
        gtk_widget_set_size_request(wheel, 200, 176);
        gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(wheel), +[](GtkDrawingArea*, cairo_t* cr, int w, int h, gpointer self) {
            static_cast<ChatWindow*>(self)->drawWheel(cr, w, h);
        }, this, nullptr);
        GtkGesture* click = gtk_gesture_click_new();
        g_signal_connect(click, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer self) {
            static_cast<ChatWindow*>(self)->wheelClicked(x, y);
        }), this);
        gtk_widget_add_controller(wheel, GTK_EVENT_CONTROLLER(click));
        gtk_widget_set_tooltip_text(wheel, "Emotion wheel: pick the face for your next line");
        gtk_box_append(GTK_BOX(lower), wheel);
        gtk_paned_set_end_child(GTK_PANED(pane), lower);
        gtk_paned_set_position(GTK_PANED(pane), 260);
        previewBox = lower;
        return pane;
    }

    // --- emotion wheel
    static constexpr double kRing = 0.36;
    void wheelCenter(int w, int h, double& cx, double& cy, double& radius) const {
        cx = w / 2.0; cy = h / 2.0;
        radius = std::min(w, h) * kRing;
    }
    void drawWheel(cairo_t* cr, int w, int h) {
        double cx, cy, r;
        wheelCenter(w, h, cx, cy, r);
        cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.25);
        cairo_arc(cr, cx, cy, r * 0.45, 0, 2 * M_PI);
        cairo_fill(cr);
        auto face = [&](double x, double y, const char* glyph, bool chosen) {
            const int size = 26;
            if (chosen) {
                const unsigned accent = currentTextTheme().accent;
                cairo_set_source_rgba(cr, ((accent >> 16) & 255) / 255.0, ((accent >> 8) & 255) / 255.0, (accent & 255) / 255.0, 0.9);
                cairo_arc(cr, x, y, size * 0.75, 0, 2 * M_PI);
                cairo_fill(cr);
            }
            const Image icon = engine->icon(glyph, size, 2);
            if (icon.empty()) return;
            cairo_surface_t* surface = cairo_image_surface_create_for_data(
                reinterpret_cast<unsigned char*>(const_cast<std::uint32_t*>(icon.pixels.data())), CAIRO_FORMAT_ARGB32,
                icon.width, icon.height, icon.width * 4);
            cairo_save(cr);
            cairo_translate(cr, x - size / 2.0, y - size / 2.0);
            cairo_scale(cr, double(size) / icon.width, double(size) / icon.height);
            cairo_set_source_surface(cr, surface, 0, 0);
            cairo_paint(cr);
            cairo_restore(cr);
            cairo_surface_destroy(surface);
        };
        for (int i = 0; i < 8; ++i) {
            const double angle = -M_PI / 2 + i * M_PI / 4;
            face(cx + r * std::cos(angle), cy + r * std::sin(angle), kWheelFaces[i].glyph, kWheelFaces[i].emotion == emotion);
        }
        face(cx, cy, "glyphs/neutral", emotion < 0);
    }
    void wheelClicked(double x, double y) {
        double cx, cy, r;
        wheelCenter(gtk_widget_get_width(wheel), gtk_widget_get_height(wheel), cx, cy, r);
        int chosen = -1;
        double best = 18 * 18;
        if ((x - cx) * (x - cx) + (y - cy) * (y - cy) < best) chosen = -2;
        for (int i = 0; i < 8; ++i) {
            const double angle = -M_PI / 2 + i * M_PI / 4;
            const double dx = x - (cx + r * std::cos(angle)), dy = y - (cy + r * std::sin(angle));
            if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; chosen = i; }
        }
        if (chosen == -1) return;
        emotion = chosen == -2 ? -1 : kWheelFaces[chosen].emotion;
        gtk_widget_queue_draw(wheel);
        refreshPreview();
    }

    // --- script menus (mIRC "menu" blocks)
    static std::string menuLabel(const std::string& text) {  // "_" would be a mnemonic
        std::string out;
        for (char c : text) { if (c == '_') out += '_'; out += c; }
        return out;
    }
    static void fillMenu(GMenu* into, const std::vector<comic_script::MenuItem>& items) {
        GMenu* part = g_menu_new();
        auto flush = [&] {
            if (g_menu_model_get_n_items(G_MENU_MODEL(part)) > 0) g_menu_append_section(into, nullptr, G_MENU_MODEL(part));
            g_object_unref(part);
            part = g_menu_new();
        };
        for (const auto& item : items) {
            if (item.separator) { flush(); continue; }
            if (item.id == 0) {
                GMenu* sub = g_menu_new();
                fillMenu(sub, item.children);
                g_menu_append_submenu(part, menuLabel(item.label).c_str(), G_MENU_MODEL(sub));
                g_object_unref(sub);
                continue;
            }
            GMenuItem* entry = g_menu_item_new(menuLabel(item.label).c_str(), nullptr);
            g_menu_item_set_action_and_target_value(entry, "win.script-menu", g_variant_new_int32(item.id));
            g_menu_append_item(part, entry);
            g_object_unref(entry);
        }
        flush();
        g_object_unref(part);
    }
    std::vector<comic_script::MenuItem> scriptMenu(const char* kind, const std::vector<std::string>& selection = {}) {
        if (!scripts) return {};
        return scripts->menu(kind, selection, session ? session->channel() : std::string());
    }
    // Tools > Script Commands: refilled when the room or its members change.
    void refreshScriptCommands() {
        if (!g_scriptCommands) return;
        g_menu_remove_all(g_scriptCommands);
        const auto items = scriptMenu("menubar");
        if (items.empty()) g_menu_append(g_scriptCommands, "(No script commands)", "win.no-script-commands");
        else fillMenu(g_scriptCommands, items);
    }
    void memberMenu(double x, double y) {
        GtkFlowBoxChild* child = gtk_flow_box_get_child_at_pos(GTK_FLOW_BOX(memberList), int(x), int(y));
        if (!child) return;
        const std::string nick = nickOf(child);
        if (nick.empty()) return;
        gtk_flow_box_select_child(GTK_FLOW_BOX(memberList), child);
        popupPerson(memberList, nick, x, y);
    }
    static std::string nickOf(GtkFlowBoxChild* child) {
        GtkWidget* cell = child ? gtk_flow_box_child_get_child(child) : nullptr;
        const auto* nick = cell ? static_cast<const char*>(g_object_get_data(G_OBJECT(cell), "nick")) : nullptr;
        return nick ? nick : "";
    }
    // The menu for a person, at (x, y) in parent.
    void popupPerson(GtkWidget* parent, const std::string& nick, double x, double y) {
        const auto items = scriptMenu("nicklist", {nick});
        GMenu* model = g_menu_new();
        GMenu* people = g_menu_new();
        appendMemberItems(people, nick);
        g_menu_append_section(model, nick.c_str(), G_MENU_MODEL(people));
        g_object_unref(people);
        if (!items.empty()) {
            GMenu* scripted = g_menu_new();
            fillMenu(scripted, items);
            g_menu_append_section(model, nullptr, G_MENU_MODEL(scripted));
            g_object_unref(scripted);
        }
        GtkWidget* popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(model));
        g_object_unref(model);
        // A text view lays out only its own children, so the menu hangs from its scroller.
        GtkWidget* host = GTK_IS_TEXT_VIEW(parent) ? gtk_widget_get_parent(parent) : parent;
        double hx = x, hy = y;
        if (host != parent) {
            graphene_point_t from = GRAPHENE_POINT_INIT(float(x), float(y)), to;
            if (gtk_widget_compute_point(parent, host, &from, &to)) { hx = to.x; hy = to.y; }
        }
        gtk_widget_set_parent(popover, host);
        const GdkRectangle at = {int(hx), int(hy), 1, 1};
        gtk_popover_set_pointing_to(GTK_POPOVER(popover), &at);
        gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
        g_signal_connect(popover, "closed", G_CALLBACK(+[](GtkPopover* self, gpointer) {
            g_idle_add(+[](gpointer widget) -> gboolean { gtk_widget_unparent(GTK_WIDGET(widget)); return G_SOURCE_REMOVE; }, self);
        }), nullptr);
        gtk_popover_popup(GTK_POPOVER(popover));
    }

    // --- message actions: right-click a line of a room's transcript to
    // reply, react, edit your own or (an operator) remove one for everyone.
    std::string replyTo, editingId;
    GtkWidget* composeLabel = nullptr;
    static std::string shorten(const std::string& text, size_t most) {
        if (g_utf8_strlen(text.c_str(), -1) <= glong(most)) return text;
        gchar* cut = g_utf8_substring(text.c_str(), 0, glong(most));
        std::string out = std::string(cut) + "…";
        g_free(cut);
        return out;
    }
    // Text as sent, without the Comic Chat pose annotation; formatting stays.
    static std::string withoutPose(std::string text) {
        if (text.rfind("(#", 0) == 0)
            if (const auto end = text.find(") "); end != std::string::npos) text.erase(0, end + 2);
        return text;
    }
    std::string quoteOf(const Room::Line& line) const {
        return line.who + ": “" + shorten(current().engine->plainText(line.text), 40) + "”";
    }
    // Writes line at *at: "[12:34] <@nick> text", with what was done to it.
    void writeLine(GtkTextBuffer* buffer, GtkTextIter* at, const Room::Line& line) {
        if (line.removed) {
            insertTime(buffer, at, line.stamp);
            insertTagged(buffer, at, "\t\t", "m");
            insertTagged(buffer, at, "(message removed)", "muted");
            return;
        }
        const bool mine = session && g_ascii_strcasecmp(line.who.c_str(), session->nick().c_str()) == 0;
        insertChat(buffer, at, line.stamp, line.rank, line.who, line.text, line.action,
                   !mine && mentionsMe(line.text), line.quote);
        if (line.edited) insertTagged(buffer, at, " (edited)", "muted");
        for (const auto& [emoji, people] : line.reactions)
            insertTagged(buffer, at, "  " + emoji + (people.size() > 1 ? " " + std::to_string(people.size()) : std::string()), nullptr);
    }
    // The sender's status mark in a room: "@", "+" or none.
    std::string rankIn(const std::string& room, const std::string& nick) const {
        const char symbol = session ? session->symbol(room, nick) : 0;
        return symbol ? std::string(1, symbol) : std::string();
    }
    void appendLine(Room& room, const std::string& id, const std::string& who, const std::string& text, bool action,
                    const std::string& parent) {
        Room::Line line;
        line.id = id;
        line.who = who;
        line.text = text;
        line.action = action;
        if (!parent.empty()) {
            const auto found = room.lines.find(parent);
            line.quote = found != room.lines.end() ? quoteOf(found->second) : std::string("an earlier message");
        }
        line.stamp = clockNow();
        line.rank = rankIn(room.name, who);
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(room.text));
        const std::string name = "m:" + id;
        const bool keep = IrcSession::safeId(id) && !room.lines.count(id) && !gtk_text_buffer_get_mark(buffer, name.c_str());
        GtkTextIter end;
        startLine(buffer, &end);
        if (keep) line.mark = gtk_text_buffer_create_mark(buffer, name.c_str(), &end, TRUE);
        writeLine(buffer, &end, line);
        scrollToEnd(room.text);
        if (!keep) return;
        room.lines.emplace(id, std::move(line));
        room.lineOrder.push_back(id);
        while (room.lineOrder.size() > 2000) {
            const auto old = room.lines.find(room.lineOrder.front());
            if (old != room.lines.end()) {
                if (old->second.mark) gtk_text_buffer_delete_mark(buffer, old->second.mark);
                room.lines.erase(old);
            }
            room.lineOrder.pop_front();
        }
    }
    void renderLine(Room& room, const Room::Line& line) {
        if (!line.mark || gtk_text_mark_get_deleted(line.mark)) return;
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(room.text));
        GtkTextIter start, end;
        gtk_text_buffer_get_iter_at_mark(buffer, &start, line.mark);
        end = start;
        if (!gtk_text_iter_ends_line(&end)) gtk_text_iter_forward_to_line_end(&end);
        gtk_text_buffer_delete(buffer, &start, &end);
        gtk_text_buffer_get_iter_at_mark(buffer, &start, line.mark);
        writeLine(buffer, &start, line);
    }
    // The msgid of the line under (x, y) in a room's transcript, or empty.
    std::string lineAt(Room& room, double x, double y) {
        int bx = 0, by = 0;
        gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(room.text), GTK_TEXT_WINDOW_WIDGET, int(x), int(y), &bx, &by);
        GtkTextIter at;
        if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(room.text), &at, bx, by)) return {};
        gtk_text_iter_set_line_offset(&at, 0);
        std::string id;
        GSList* marks = gtk_text_iter_get_marks(&at);
        for (GSList* m = marks; m; m = m->next)
            if (const char* name = gtk_text_mark_get_name(GTK_TEXT_MARK(m->data)); name && std::strncmp(name, "m:", 2) == 0)
                id = name + 2;
        g_slist_free(marks);
        return room.lines.count(id) ? id : std::string();
    }
    void messageMenu(Room& room, double x, double y) {
        const std::string id = lineAt(room, x, y);
        if (id.empty() || &room != &current() || !session) return;
        const Room::Line& line = room.lines.at(id);
        if (line.removed) return;
        GMenu* model = g_menu_new();
        auto item = [](GMenu* into, const char* label, const std::string& request) {
            GMenuItem* entry = g_menu_item_new(label, nullptr);
            g_menu_item_set_action_and_target_value(entry, "win.message", g_variant_new_string(request.c_str()));
            g_menu_append_item(into, entry);
            g_object_unref(entry);
        };
        if (session->canTag()) {
            item(model, "_Reply", "reply\n" + id);
            GMenu* react = g_menu_new();
            const std::string me = lowered(session->nick());
            for (const char* emoji : {"\xF0\x9F\x91\x8D", "\xE2\x9D\xA4\xEF\xB8\x8F", "\xF0\x9F\x98\x82",
                                      "\xF0\x9F\x98\xAE", "\xF0\x9F\x98\xA2", "\xF0\x9F\x8E\x89"}) {
                const auto found = line.reactions.find(emoji);
                const bool mine = found != line.reactions.end() && found->second.count(me);
                const std::string label = mine ? std::string("Remove ") + emoji : std::string(emoji);
                item(react, label.c_str(), std::string("react\n") + id + "\n" + emoji + (mine ? "\n0" : "\n1"));
            }
            g_menu_append_submenu(model, "R_eact", G_MENU_MODEL(react));
            g_object_unref(react);
        }
        if (session->canEdit() && !line.action && lowered(line.who) == lowered(session->nick())) item(model, "_Edit", "edit\n" + id);
        if (session->canRemove()) item(model, "Remove for E_veryone…", "remove\n" + id);
        if (g_menu_model_get_n_items(G_MENU_MODEL(model)) == 0) {
            item(model, "_Copy Text", "copy\n" + id);
        } else {
            GMenu* more = g_menu_new();
            item(more, "_Copy Text", "copy\n" + id);
            g_menu_append_section(model, nullptr, G_MENU_MODEL(more));
            g_object_unref(more);
        }
        const auto scriptItems = scriptMenu("channel");
        if (!scriptItems.empty()) {
            GMenu* scripted = g_menu_new();
            fillMenu(scripted, scriptItems);
            g_menu_append_section(model, nullptr, G_MENU_MODEL(scripted));
            g_object_unref(scripted);
        }
        GtkWidget* popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(model));
        g_object_unref(model);
        gtk_widget_set_parent(popover, room.text);
        const GdkRectangle at = {int(x), int(y), 1, 1};
        gtk_popover_set_pointing_to(GTK_POPOVER(popover), &at);
        gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
        g_signal_connect(popover, "closed", G_CALLBACK(+[](GtkPopover* self, gpointer) {
            g_idle_add(+[](gpointer widget) -> gboolean { gtk_widget_unparent(GTK_WIDGET(widget)); return G_SOURCE_REMOVE; }, self);
        }), nullptr);
        gtk_popover_popup(GTK_POPOVER(popover));
    }
    void showComposeContext(const std::string& text) {
        gtk_label_set_text(GTK_LABEL(composeLabel), text.c_str());
        gtk_widget_set_visible(composeLabel, !text.empty());
    }
    void cancelCompose(bool clearEdit) {
        const bool wasEditing = !editingId.empty();
        replyTo.clear();
        editingId.clear();
        if (composeLabel) showComposeContext({});
        if (wasEditing && clearEdit && input) gtk_editable_set_text(GTK_EDITABLE(input), "");
    }
    // "reply\nID", "react\nID\nEMOJI\n1|0", "edit\nID", "remove\nID" or "copy\nID".
    void messageAction(const std::string& request) {
        std::vector<std::string> part;
        for (size_t at = 0;;) {
            const auto end = request.find('\n', at);
            part.push_back(request.substr(at, end == std::string::npos ? std::string::npos : end - at));
            if (end == std::string::npos) break;
            at = end + 1;
        }
        if (part.size() < 2 || !session) return;
        Room& room = current();
        const auto found = room.lines.find(part[1]);
        if (found == room.lines.end()) return;
        const Room::Line& line = found->second;
        const std::string& id = part[1];
        if (part[0] == "copy") {
            gdk_clipboard_set_text(gtk_widget_get_clipboard(window), line.text.c_str());
        } else if (part[0] == "reply") {
            if (!session->canTag()) { appendStatus("Replies need a server with message tags"); return; }
            editingId.clear();
            replyTo = id;
            showComposeContext("Replying to " + quoteOf(line) + " · Esc cancels");
            gtk_entry_grab_focus_without_selecting(GTK_ENTRY(input));
        } else if (part[0] == "react" && part.size() == 4) {
            if (!session->react(id, part[2], part[3] == "1")) appendStatus("Reactions need a server with message tags");
        } else if (part[0] == "edit") {
            if (!session->canEdit() || lowered(line.who) != lowered(session->nick())) {
                appendStatus("This server does not accept message edits");
                return;
            }
            replyTo.clear();
            editingId = id;
            gtk_editable_set_text(GTK_EDITABLE(input), line.text.c_str());
            gtk_editable_set_position(GTK_EDITABLE(input), -1);
            showComposeContext("Editing your message · Esc cancels");
            gtk_entry_grab_focus_without_selecting(GTK_ENTRY(input));
        } else if (part[0] == "remove") {
            if (!session->canRemove()) { appendStatus("Removing messages needs an account on a server that allows it"); return; }
            GtkAlertDialog* dialog = gtk_alert_dialog_new("Remove this message for everyone in %s?", room.name.c_str());
            gtk_alert_dialog_set_detail(dialog, ("“" + shorten(line.text, 120) + "”\nOnly room operators can remove messages.").c_str());
            const char* buttons[] = {"Cancel", "Remove", nullptr};
            gtk_alert_dialog_set_buttons(dialog, buttons);
            gtk_alert_dialog_set_cancel_button(dialog, 0);
            gtk_alert_dialog_set_default_button(dialog, 0);
            struct Ask { std::shared_ptr<bool> alive; ChatWindow* window; std::string room, id; };
            gtk_alert_dialog_choose(dialog, GTK_WINDOW(window), nullptr, +[](GObject* source, GAsyncResult* result, gpointer data) {
                std::unique_ptr<Ask> ask(static_cast<Ask*>(data));
                if (gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result, nullptr) != 1 || !*ask->alive) return;
                ChatWindow* w = ask->window;
                // Only in the same room, still in front.
                if (w->session && g_ascii_strcasecmp(w->session->channel().c_str(), ask->room.c_str()) == 0 &&
                    !w->session->removeMessage(ask->id))
                    w->appendStatus("The message could not be removed");
            }, new Ask{alive, this, room.name, id});
            g_object_unref(dialog);
        }
    }

    // --- rooms
    Room& current() { return *rooms[active]; }
    const Room& current() const { return *rooms[active]; }
    int roomAt(const std::string& name) const {
        if (name.empty()) return -1;
        for (size_t i = 0; i < rooms.size(); ++i)
            if (g_ascii_strcasecmp(rooms[i]->name.c_str(), name.c_str()) == 0) return int(i);
        return -1;
    }
    // The room the session's event concerns: the one in front when it names none.
    Room& eventRoom() {
        const int at = session ? roomAt(session->eventRoom()) : -1;
        return at < 0 ? current() : *rooms[size_t(at)];
    }
    void buildRoom(Room& room) {
        room.stack = gtk_stack_new();
        room.picture = gtk_picture_new();
        gtk_picture_set_can_shrink(GTK_PICTURE(room.picture), TRUE);
        gtk_widget_set_halign(room.picture, GTK_ALIGN_START);
        gtk_widget_set_valign(room.picture, GTK_ALIGN_START);
        room.scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(room.scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(room.scroll), room.picture);
        gtk_stack_add_named(GTK_STACK(room.stack), room.scroll, "comic");
        room.text = newTextWindow();
        watchNames(room.text);
        GtkWidget* textScroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(textScroll), room.text);
        gtk_stack_add_named(GTK_STACK(room.stack), textScroll, "text");
        g_object_set_data(G_OBJECT(room.text), "room", &room);
        GtkGesture* secondary = gtk_gesture_click_new();
        gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(secondary), GDK_BUTTON_SECONDARY);
        g_signal_connect(secondary, "pressed", G_CALLBACK(+[](GtkGestureClick* gesture, int, double x, double y, gpointer self) {
            GtkWidget* view = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
            auto* room = static_cast<Room*>(g_object_get_data(G_OBJECT(view), "room"));
            if (room && nameAt(view, x, y).empty()) static_cast<ChatWindow*>(self)->messageMenu(*room, x, y);
        }), this);
        gtk_widget_add_controller(room.text, GTK_EVENT_CONTROLLER(secondary));
        gtk_stack_set_visible_child_name(GTK_STACK(room.stack), textMode ? "text" : "comic");
        GtkWidget* tab = tabLabel("glyphs/member-say", "Room");
        room.label = static_cast<GtkWidget*>(g_object_get_data(G_OBJECT(tab), "label"));
        // The tab's close button leaves the room.
        room.close = gtk_button_new_from_icon_name("window-close-symbolic");
        gtk_button_set_has_frame(GTK_BUTTON(room.close), FALSE);
        gtk_widget_set_tooltip_text(room.close, "Leave this room");
        gtk_widget_set_visible(room.close, FALSE);
        g_object_set_data(G_OBJECT(room.close), "room", &room);
        g_signal_connect(room.close, "clicked", G_CALLBACK(+[](GtkButton* button, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            auto* room = static_cast<Room*>(g_object_get_data(G_OBJECT(button), "room"));
            if (w->session && room && !room->name.empty()) w->session->part(room->name);
        }), this);
        gtk_box_append(GTK_BOX(tab), room.close);
        // The tab's page: the topic, when the room has one, above the room.
        room.box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(room.box, "cc-room");
        room.topicLabel = gtk_label_new("");
        gtk_widget_set_name(room.topicLabel, "topic-strip");
        gtk_label_set_xalign(GTK_LABEL(room.topicLabel), 0);
        gtk_label_set_wrap(GTK_LABEL(room.topicLabel), TRUE);
        gtk_label_set_lines(GTK_LABEL(room.topicLabel), 2);
        gtk_label_set_ellipsize(GTK_LABEL(room.topicLabel), PANGO_ELLIPSIZE_END);
        gtk_label_set_selectable(GTK_LABEL(room.topicLabel), TRUE);
        gtk_widget_set_margin_start(room.topicLabel, 8);
        gtk_widget_set_margin_end(room.topicLabel, 8);
        gtk_widget_set_margin_top(room.topicLabel, 4);
        gtk_widget_set_margin_bottom(room.topicLabel, 4);
        gtk_widget_set_visible(room.topicLabel, FALSE);
        room.topicByLabel = gtk_label_new("");
        gtk_widget_set_name(room.topicByLabel, "topic-by");
        gtk_widget_add_css_class(room.topicByLabel, "caption");
        gtk_label_set_xalign(GTK_LABEL(room.topicByLabel), 0);
        gtk_label_set_ellipsize(GTK_LABEL(room.topicByLabel), PANGO_ELLIPSIZE_END);
        gtk_widget_set_margin_start(room.topicByLabel, 8);
        gtk_widget_set_margin_end(room.topicByLabel, 8);
        gtk_widget_set_margin_bottom(room.topicByLabel, 4);
        gtk_widget_set_visible(room.topicByLabel, FALSE);
        gtk_widget_set_vexpand(room.stack, TRUE);
        gtk_box_append(GTK_BOX(room.box), room.topicLabel);
        gtk_box_append(GTK_BOX(room.box), room.topicByLabel);
        gtk_box_append(GTK_BOX(room.box), room.stack);
        gtk_notebook_insert_page(GTK_NOTEBOOK(tabs), room.box, tab, int(rooms.size()));
        GtkAdjustment* adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(room.scroll));
        g_signal_connect(adjustment, "value-changed", G_CALLBACK(+[](GtkAdjustment* a, gpointer data) {
            static_cast<Room*>(data)->stick =
                gtk_adjustment_get_value(a) + gtk_adjustment_get_page_size(a) >= gtk_adjustment_get_upper(a) - 8;
        }), &room);
    }
    void forgetRoomWidgets(Room& room) {
        g_signal_handlers_disconnect_by_data(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(room.scroll)), &room);
        g_object_set_data(G_OBJECT(room.close), "room", nullptr);
        g_object_set_data(G_OBJECT(room.text), "room", nullptr);
    }
    // A new room's tab, drawn the way the room in front is.
    Room& addRoom() {
        auto room = std::make_unique<Room>();
        room->engine = std::make_unique<ComicEngine>(g_argv0);
        ComicEngine& art = *room->engine;
        art.setBubbleStyle(engine->bubbleStyle());
        applyNames(art);
        art.setPanelSize(panelSize);
        art.setPanelColumns(panelColumns);
        art.setDark(darkPage, currentTextTheme().background);
        art.setComicFont(fontFamily, fontPoints);
        art.selectLocalAvatar(engine->localAvatar());
        art.setBackdrop(engine->backdrop());
        Room& made = *room;
        rooms.push_back(std::move(room));
        buildRoom(made);
        return made;
    }
    void forEachEngine(const std::function<void(ComicEngine&)>& apply) {
        for (auto& room : rooms) apply(*room->engine);
        pageDirty = true;
    }
    void updateTab(const Room& room) {
        setTabIcon(room.label, room.unread ? "glyphs/member-alert" : "glyphs/member-say");
        const std::string name = room.name.empty() ? "Room" : room.name;
        gchar* escaped = g_markup_escape_text(name.c_str(), -1);
        const std::string markup = room.unread ? std::string("<b>") + escaped + "</b>" : std::string(escaped);
        g_free(escaped);
        gtk_label_set_markup(GTK_LABEL(room.label), markup.c_str());
        gtk_widget_set_visible(room.close, !room.name.empty());
    }
    // Points the window's page, transcript and engine at one room.
    void showRoom(size_t at) {
        active = at;
        Room& room = *rooms[at];
        engine = room.engine.get();
        roomStack = room.box;
        page = room.picture;
        pageScroll = room.scroll;
        roomView = room.text;
        pageWidth = 0;
        pageDirty = true;
        room.unread = false;
        updateTab(room);
    }
    // Brings a room to the front: what you type and the room tools go there.
    void activateRoom(size_t at, bool showTab) {
        if (at != active) cancelCompose(true);
        showRoom(at);
        typists.clear();
        typingActive = false;
        refreshTyping();
        if (session && !current().name.empty()) session->focus(current().name);
        if (secure) secure->select(session ? session->channel() : std::string());
        // A call belongs to the room it was made in, as in the Qt client.
        if (call && g_ascii_strcasecmp(call->room().c_str(), current().name.c_str()) != 0)
            endCall("Left the call in " + call->room());
        if (showTab) {
            switchingTabs = true;
            gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), gtk_notebook_page_num(GTK_NOTEBOOK(tabs), roomStack));
            switchingTabs = false;
        }
        if (session) setActionEnabled("sync-backdrop", session->isOperator());
        updateTitle();
        refreshMembers();
    }
    void tabSwitched(GtkWidget* child) {
        if (switchingTabs) return;
        updateTitle();
        for (size_t i = 0; i < rooms.size(); ++i)
            if (rooms[i]->box == child) { if (i != active || rooms[i]->unread) activateRoom(i, false); return; }
        for (auto& query : queries)
            if (query->page == child) {
                query->unread = false;
                updateQueryTab(*query);
                updateTitle();
                scrollToEnd(query->view);
                return;
            }
    }
    // Join a room, or bring forward one you are in already.
    void joinRoom(const std::string& name) {
        if (!session || name.empty()) return;
        const int at = roomAt(name);
        if (at >= 0) activateRoom(size_t(at), true);
        else session->join(name);
    }
    // Room > Create Room: its name, then what to set once you are in it.
    std::string creating, creatingTopic;
    void askCreateRoom() {
        if (!session || !session->registered()) { appendStatus("Connect to a server first"); return; }
        askText("Create Room", "Name of the new room:", std::string("#"), [this](const std::string& name) {
            if (name.empty() || name == "#" || name.find_first_of(" ,\r\n") != std::string::npos) return;
            const std::string room = name[0] == '#' || name[0] == '&' ? name : "#" + name;
            askText("Create Room", "Topic for " + room + " (may be empty):", std::string(), [this, room](const std::string& topic) {
                if (!session || !session->registered()) return;
                creating = room;
                creatingTopic = topic;
                session->join(room);
            });
        });
    }
    // You are in a room you asked to create: set it up, if it is yours.
    void finishCreating(const Room& room) {
        if (creating.empty() || g_ascii_strcasecmp(room.name.c_str(), creating.c_str()) != 0 || &room != &current()) return;
        creating.clear();
        if (creatingTopic.empty()) return;
        if (session->isOperator()) session->setTopic(creatingTopic);
        else appendStatus("That room already existed, so its topic was left alone");
    }
    void showTopicOf(Room& room) {
        const std::string topic = room.topic.empty() ? std::string() : room.engine->plainText(room.topic);
        gtk_label_set_text(GTK_LABEL(room.topicLabel), topic.c_str());
        gtk_widget_set_tooltip_text(room.topicLabel, topic.c_str());
        gtk_widget_set_visible(room.topicLabel, !topic.empty());
        gtk_label_set_text(GTK_LABEL(room.topicByLabel), room.topicBy.c_str());
        gtk_widget_set_visible(room.topicByLabel, !topic.empty() && !room.topicBy.empty());
        gtk_widget_set_margin_bottom(room.topicLabel, topic.empty() || room.topicBy.empty() ? 4 : 0);
    }
    void roomJoined(const std::string& name) {
        int at = roomAt(name);
        if (at < 0) {
            if (rooms.size() == 1 && rooms[0]->name.empty()) at = 0;
            else { addRoom(); at = int(rooms.size() - 1); }
        }
        Room& room = *rooms[size_t(at)];
        room.name = name;
        room.topic.clear();
        room.topicBy.clear();
        showTopicOf(room);
        room.stick = true;
        room.engine->beginChannel(session->nick());
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(room.text)), "", 0);
        activateRoom(size_t(at), true);
    }
    void roomLeft(const std::string& name) {
        const int at = roomAt(name);
        if (at < 0) return;
        if (properties && g_ascii_strcasecmp(properties->room.c_str(), name.c_str()) == 0)
            gtk_window_destroy(GTK_WINDOW(properties->window));
        if (rooms.size() == 1) {
            // The last room: its tab stays, empty, for the next one.
            Room& room = *rooms[0];
            room.name.clear();
            room.topic.clear();
            room.topicBy.clear();
            showTopicOf(room);
            room.unread = false;
            room.engine->beginChannel({});
            showRoom(0);
            updateTitle();
            refreshMembers();
            return;
        }
        const size_t gone = size_t(at);
        forgetRoomWidgets(*rooms[gone]);
        switchingTabs = true;
        gtk_notebook_remove_page(GTK_NOTEBOOK(tabs), gtk_notebook_page_num(GTK_NOTEBOOK(tabs), rooms[gone]->box));
        switchingTabs = false;
        rooms.erase(rooms.begin() + std::ptrdiff_t(gone));
        size_t next = active == gone ? std::min(gone, rooms.size() - 1) : active > gone ? active - 1 : active;
        // The tab now showing wins, if it is a room.
        GtkWidget* shown = gtk_notebook_get_nth_page(GTK_NOTEBOOK(tabs), gtk_notebook_get_current_page(GTK_NOTEBOOK(tabs)));
        for (size_t i = 0; i < rooms.size(); ++i)
            if (rooms[i]->box == shown) next = i;
        activateRoom(next, false);
    }
    // News in a room behind the one in front marks its tab.
    void touched(Room& room) {
        if (&room == &current()) pageDirty = true;
        if (shownPage() != room.box && !room.unread) { room.unread = true; updateTab(room); }
    }

    // --- members and preview
    void refreshMembers() {
        while (GtkWidget* child = gtk_widget_get_first_child(memberList))
            gtk_flow_box_remove(GTK_FLOW_BOX(memberList), child);
        auto members = session && !session->channel().empty() ? engine->members() : std::vector<std::string>{};
        const std::string room = session ? session->channel() : std::string();
        auto place = [&](const std::string& nick) {
            static const std::string order = "~&@%+";
            const char symbol = session->symbol(room, nick);
            const size_t at = symbol ? order.find(symbol) : std::string::npos;
            return at == std::string::npos ? order.size() : at;
        };
        std::sort(members.begin(), members.end(), [&](const std::string& a, const std::string& b) {
            const size_t x = place(a), y = place(b);
            return x != y ? x < y : g_ascii_strcasecmp(a.c_str(), b.c_str()) < 0;
        });
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(memberList), textMode ? 1 : 8);
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(memberList), 1);
        for (const auto& nick : members) {
            GtkWidget* cell = gtk_box_new(textMode ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, 2);
            if (!textMode) {
                GtkWidget* picture = gtk_image_new();
                if (GdkTexture* texture = textureOf(engine->memberIcon(nick, 40, 2))) {
                    gtk_image_set_from_paintable(GTK_IMAGE(picture), GDK_PAINTABLE(texture));
                    g_object_unref(texture);
                }
                gtk_image_set_pixel_size(GTK_IMAGE(picture), 40);
                gtk_box_append(GTK_BOX(cell), picture);
            }
            const char symbol = session->symbol(room, nick);
            const bool away = session->isAway(nick);
            // The status icon: before the name, or a badge by the portrait.
            const bool ignored = menuIgnores.count(lowered(nick)) || flood.ignored(nick, {});
            const std::string status = memberStatusGlyph(symbol, away, ignored);
            if (textMode) {
                gtk_box_append(GTK_BOX(cell), glyphImage(*engine, status.c_str(), 16));
            } else if (status != "glyphs/member-say") {
                GtkWidget* picture = gtk_widget_get_first_child(cell);
                g_object_ref(picture);
                gtk_box_remove(GTK_BOX(cell), picture);
                GtkWidget* overlay = gtk_overlay_new();
                gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
                g_object_unref(picture);
                GtkWidget* badge = glyphImage(*engine, status.c_str(), 16);
                gtk_widget_set_halign(badge, GTK_ALIGN_START);
                gtk_widget_set_valign(badge, GTK_ALIGN_START);
                gtk_overlay_add_overlay(GTK_OVERLAY(overlay), badge);
                gtk_box_append(GTK_BOX(cell), overlay);
            }
            const std::string mark = symbol ? std::string(1, symbol) : std::string();
            const char* colour = symbol == '+' ? (darkTheme() ? "#74c0dd" : "#005f87") : (darkTheme() ? "#6cc26c" : "#007a00");
            const TextTheme& t = currentTextTheme();
            const std::string shade = hexColour(textMode && !t.classic && !away ? nickColour(t, nick) : t.text);
            gchar* markup = textMode && !t.classic && !away
                ? g_markup_printf_escaped("<span foreground=\"%s\" weight=\"bold\">%s</span><span foreground=\"%s\">%s</span>",
                                          colour, mark.c_str(), shade.c_str(), nick.c_str())
                : g_markup_printf_escaped("<span foreground=\"%s\" weight=\"bold\">%s</span>%s", colour, mark.c_str(), nick.c_str());
            GtkWidget* name = gtk_label_new(nullptr);
            gtk_label_set_markup(GTK_LABEL(name), markup);
            g_free(markup);
            gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(name), textMode ? 24 : 10);
            if (textMode) {
                gtk_label_set_xalign(GTK_LABEL(name), 0);
                gtk_widget_add_css_class(name, "monospace");
            }
            if (away) gtk_widget_add_css_class(name, "dim-label");
            gtk_box_append(GTK_BOX(cell), name);
            g_object_set_data_full(G_OBJECT(cell), "nick", g_strdup(nick.c_str()), g_free);
            gtk_widget_set_tooltip_text(cell, away ? (nick + " (away)").c_str() : nick.c_str());
            gtk_flow_box_append(GTK_FLOW_BOX(memberList), cell);
        }
        gtk_label_set_text(GTK_LABEL(membersLabel), members.empty() ? "" : (std::to_string(members.size()) + " member(s)").c_str());
        refreshScriptCommands();
        refreshPreview();
    }
    void refreshPreview() {
        const int width = std::max(120, gtk_widget_get_width(previewBox) ? gtk_widget_get_width(previewBox) : 220);
        // Adwaita's window colours; the art needs an opaque backdrop.
        const std::uint32_t background = 0xff000000u | currentTextTheme().panel;
        if (GdkTexture* texture = textureOf(engine->character({}, emotion, width, 210, 2, background))) {
            gtk_picture_set_paintable(GTK_PICTURE(preview), GDK_PAINTABLE(texture));
            g_object_unref(texture);
        }
    }

    // --- page
    void idle() {
        engine->pump();
        if (session) session->tick();
        if (session && session->wasReady()) reconnectAttempt = 0;
        if (scripts) scripts->tick();
        if (!typists.empty() && ++typingTicks % 25 == 0) refreshTyping();
        const int width = gtk_widget_get_width(pageScroll);
        const int height = gtk_widget_get_height(pageScroll);
        if (width > 0 && (width != pageWidth || height != pageHeightSeen)) {
            pageWidth = width;
            pageHeightSeen = height;
            pageDirty = true;
        }
        if (!pageDirty || width <= 0 || textMode) return;
        pageDirty = false;
        const double scale = gtk_widget_get_scale_factor(window);
        engine->setViewport(width, height, scale);
        const Image image = engine->renderPage();
        if (GdkTexture* texture = textureOf(image)) {
            gtk_picture_set_paintable(GTK_PICTURE(page), GDK_PAINTABLE(texture));
            g_object_unref(texture);
            gtk_widget_set_size_request(page, int(image.width / image.scale), int(image.height / image.scale));
        }
        if (current().stick) {
            g_idle_add_once(+[](gpointer self) {
                auto* w = static_cast<ChatWindow*>(self);
                GtkAdjustment* a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w->pageScroll));
                gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a));
            }, this);
        }
    }

    // --- transcript and status
    // A line of the client's own, in a text window.
    void append(GtkWidget* view, const std::string& text) { eventLine(view, "info", "* " + text); }
    void flashStatus(const std::string& text) {
        const auto nl = text.find('\n');
        gtk_label_set_text(GTK_LABEL(statusLabel), (nl == std::string::npos ? text : text.substr(0, nl)).c_str());
        if (statusResetSource) { g_source_remove(statusResetSource); statusResetSource = 0; }
        statusResetSource = g_timeout_add_seconds(4, +[](gpointer self) -> gboolean {
            auto* w = static_cast<ChatWindow*>(self);
            w->statusResetSource = 0;
            w->updateStatusText();
            return G_SOURCE_REMOVE;
        }, this);
    }
    void updateStatusText() {
        std::string network = session ? session->networkName() : std::string{};
        if (network.empty()) network = server.network.empty() ? server.host : server.network;
        const std::string room = session ? session->channel() : std::string{};
        std::string line;
        if (!session || !connection) line = "Disconnected · choose Connect to pick a server";
        else if (!session->registered()) line = "Attempting to connect…";
        else if (room.empty()) line = "Online, but not in a room · Server: " + network;
        else line = "Now chatting in " + room + " on " + network;
        gtk_label_set_text(GTK_LABEL(statusLabel), line.c_str());
    }
    void appendStatus(const std::string& text) {
        append(statusView, text);
        flashStatus(text);
    }
    void updateCallVisibility() {
        const bool show = session && session->onyx() && RoomCall::available();
        if (callButton) gtk_widget_set_visible(callButton, show);
        if (callSeparator) gtk_widget_set_visible(callSeparator, show);
        setActionEnabled("room-call", show);
    }
    void updateTitle() {
        if (statusResetSource) { g_source_remove(statusResetSource); statusResetSource = 0; }
        updateStatusText();
        updateCallVisibility();
        std::string network = session ? session->networkName() : std::string{};
        if (network.empty()) network = server.network.empty() ? server.host : server.network;
        std::string room = session ? session->channel() : std::string{};
        if (tabs) {
            if (statusInFront()) room.clear();
            else if (const Query* query = frontQuery()) room = query->nick;
        }
        // Only a room has the side column, as on the other interfaces: its
        // people and, in a comic room, your character and the emotion wheel.
        if (tabs && memberPane) {
            const bool channel = !statusInFront() && !frontQuery();
            const bool list = configString("view", "member-list", "1") != "0";
            gtk_widget_set_visible(gtk_paned_get_start_child(GTK_PANED(memberPane)), channel && list);
            gtk_widget_set_visible(previewBox, !textMode);
            gtk_widget_set_visible(memberPane, channel && (!textMode || list));
        }
        if (nickLabel) {
            gtk_label_set_text(GTK_LABEL(nickLabel), session ? session->nick().c_str() : "");
            gtk_widget_set_visible(nickLabel, session && !session->nick().empty());
            const bool channel = !statusInFront() && !frontQuery();
            const std::string to = statusInFront() ? std::string()
                : frontQuery() ? frontQuery()->nick : session ? session->channel() : std::string();
            gtk_entry_set_placeholder_text(GTK_ENTRY(input),
                to.empty() ? "Type a command, such as /join #room" : ("Message " + to).c_str());
            for (GtkWidget* extra : balloons) gtk_widget_set_visible(extra, !textMode && channel);
        }
        std::string title = network.empty() ? "Comic Chat" : network + " - " + (room.empty() ? "Status" : room);
        gtk_window_set_title(GTK_WINDOW(window), title.c_str());
    }

    // --- sending
    void send(SpeechMode how) {
        const std::string text = gtk_editable_get_text(GTK_EDITABLE(input));
        // A whisper is a query window with the chosen person.
        if (how == SpeechMode::whisper && !frontQuery() && (text.empty() || text[0] != '/')) {
            const std::string nick = selectedMember();
            if (nick.empty() || (session && nick == session->nick())) {
                appendStatus("Choose who to whisper to in the member list");
                return;  // the text stays in the box
            }
            if (!openQuery(nick, true)) return;
            if (!text.empty() && sendQuery(nick, text, false)) gtk_editable_set_text(GTK_EDITABLE(input), "");
            return;
        }
        if (text.empty()) return;
        // Scripts first: on INPUT, aliases and /script.
        if (scripts && scripts->input(text)) {
            gtk_editable_set_text(GTK_EDITABLE(input), "");
            return;
        }
        if (text[0] == '/') {
            const auto space = text.find(' ');
            const std::string verb = text.substr(1, space == std::string::npos ? std::string::npos : space - 1);
            if (comic_sysinfo::isCommand(verb)) {
                systemInfo(verb, space == std::string::npos ? std::string() : text.substr(space + 1));
                gtk_editable_set_text(GTK_EDITABLE(input), "");
                return;
            }
            // /flood [on|off|list|clear], /ignore [nick [minutes]], /unignore nick|all
            if (comic_flood::isCommand(verb)) {
                for (const auto& line : comic_flood::command(flood, verb, space == std::string::npos ? std::string() : text.substr(space + 1)))
                    appendStatus(line);
                saveFlood();
                gtk_editable_set_text(GTK_EDITABLE(input), "");
                return;
            }
        }
        // A query window talks to that person.
        if (const Query* query = frontQuery()) {
            const std::string nick = query->nick;
            const bool me = lowered(text.substr(0, 4)) == "/me ";
            if (text[0] != '/' || me) {
                if (sendQuery(nick, me ? text.substr(4) : text, me || how == SpeechMode::action))
                    gtk_editable_set_text(GTK_EDITABLE(input), "");
                return;
            }
        }
        if (text[0] == '/') {
            const std::string verb = lowered(text.substr(1, text.find(' ') == std::string::npos ? std::string::npos : text.find(' ') - 1));
            if (verb == "close") {
                if (const Query* query = frontQuery()) closeQuery(query->page);
                gtk_editable_set_text(GTK_EDITABLE(input), "");
                return;
            }
        }
        // As in mIRC, the status window takes commands only.
        if (statusInFront() && text[0] != '/') {
            eventLine(statusView, "alert", "* You are not in a channel window");
            return;
        }
        if (text[0] == '/' && session && session->registered()) {
            const auto space = text.find(' ');
            const std::string verb = lowered(text.substr(1, space == std::string::npos ? std::string::npos : space - 1));
            static const std::set<std::string> anywhere{"msg", "query", "away", "back", "whois", "invite", "join", "nick",
                                                        "quote", "raw", "list", "help", "notice", "mode", "motd", "ctcp"};
            if (anywhere.count(verb)) {
                command(text.substr(1));
                gtk_editable_set_text(GTK_EDITABLE(input), "");
                return;
            }
        }
        if (!session || session->channel().empty()) {
            appendStatus("Join a room first");
            return;
        }
        if (session->groupRequired() && (text[0] != '/' || lowered(text.substr(0, 4)) == "/me ")) {
            // Sealed for the room's members; edits and replies stay plain-room features.
            cancelCompose(false);
            const bool action = text[0] == '/' || how == SpeechMode::action;
            sendProtected(action && text[0] == '/' ? text.substr(4) : text, action);
            typingActive = false;
            return;  // the text stays until it is sent
        }
        if (!editingId.empty() && text[0] != '/') {
            if (!session->editMessage(editingId, text)) appendStatus("This server or room does not accept message edits");
            cancelCompose(false);
            gtk_editable_set_text(GTK_EDITABLE(input), "");
            return;
        }
        if (text[0] == '/') {
            command(text.substr(1));
        } else if (how == SpeechMode::action) {
            session->say(text, how);
        } else {
            std::string announcement;
            const std::string annotation = textMode ? std::string()
                : engine->annotate(emotion, how == SpeechMode::think ? 1 : 0, announcement, true);
            if (textMode) how = SpeechMode::say;
            if (replyTo.empty() || !session->reply(replyTo, text, annotation, announcement))
                session->say(text, how, annotation, announcement);
        }
        if (text[0] != '/') cancelCompose(false);
        typingActive = false;  // the message itself ends typing
        gtk_editable_set_text(GTK_EDITABLE(input), "");
    }
    // /sysinfo [section] [-l] and /uptime: system and client statistics,
    // said in the room (like mIRC's moo.dll) or shown only to you with -l.
    void systemInfo(const std::string& verb, const std::string& rest) {
        const auto request = comic_sysinfo::parse(verb, rest);
        if (!request.valid) {
            appendStatus(comic_sysinfo::usage());
            return;
        }
        auto system = comic_sysinfo::collect();
        if (GdkDisplay* display = gdk_display_get_default(); display && !system.screenWidth) {
            GListModel* monitors = gdk_display_get_monitors(display);
            system.screens = int(g_list_model_get_n_items(monitors));
            if (system.screens > 0) {
                auto* monitor = static_cast<GdkMonitor*>(g_list_model_get_item(monitors, 0));
                GdkRectangle area{};
                gdk_monitor_get_geometry(monitor, &area);
                const int scale = std::max(1, gdk_monitor_get_scale_factor(monitor));
                system.screenWidth = area.width * scale;
                system.screenHeight = area.height * scale;
                system.refreshHz = (gdk_monitor_get_refresh_rate(monitor) + 500) / 1000;
                g_object_unref(monitor);
            }
        }
        const bool online = session && session->registered();
        comic_sysinfo::ClientStats client = online ? session->stats() : comic_sysinfo::ClientStats{};
        client.client = COMIC_CHAT_PRODUCT_VERSION " (GTK " + std::to_string(gtk_get_major_version()) + "." +
                        std::to_string(gtk_get_minor_version()) + ")";
        const bool inRoom = online && !session->channel().empty();
        if (inRoom) client.people = int(engine->members().size());
        if (request.local || !inRoom) {
            for (const auto& line : comic_sysinfo::format(system, &client, request.section, false)) appendStatus(line);
            if (!request.local) appendStatus("Not in a room: system information shown here only");
            return;
        }
        for (const auto& line : comic_sysinfo::format(system, &client, request.section, true))
            session->say(line, SpeechMode::say);
    }
    void command(const std::string& line) {
        const auto space = line.find(' ');
        const std::string verb = g_ascii_strdown(line.substr(0, space).c_str(), -1);
        const std::string rest = space == std::string::npos ? "" : line.substr(space + 1);
        const std::string first = rest.substr(0, rest.find(' '));
        const std::string tail = rest.find(' ') == std::string::npos ? std::string() : rest.substr(rest.find(' ') + 1);
        if (verb == "me") session->say(rest, SpeechMode::action);
        else if (verb == "query" && !first.empty() && first[0] != '#') {
            openQuery(first, true);
            if (!tail.empty()) sendQuery(first, tail, false);
        }
        else if (verb == "msg" && !first.empty() && first[0] != '#' && !tail.empty()) {
            session->sendPrivate(first, tail);
            if (queryAt(first) >= 0) privateLine(first, tail, false, true);
            else eventLine(frontText(), "own", "-> *" + first + "* " + tail);
        }
        else if (verb == "notice" && !first.empty() && !tail.empty()) {
            session->raw("NOTICE " + first + " :" + tail);
            eventLine(frontText(), "notice", "-> -" + first + "- " + tail);
        }
        else if (verb == "ctcp" && !first.empty() && !tail.empty()) {
            std::string what = tail;
            const auto word = what.substr(0, what.find(' '));
            gchar* upper = g_ascii_strup(word.c_str(), -1);
            what.replace(0, word.size(), upper);
            g_free(upper);
            session->ctcp(first, what);
            eventLine(frontText(), "alert", "-> [" + first + "] " + what);
        }
        else if (verb == "away") session->setAway(rest.empty() ? configString("notify", "away", "I am away from my computer") : rest);
        else if (verb == "back") session->setAway({});
        else if (verb == "whois" && !first.empty()) session->whois(first);
        else if (verb == "invite" && !first.empty()) session->invite(first, tail.substr(0, tail.find(' ')));
        else if (verb == "topic" && !session->channel().empty() && !rest.empty()) session->setTopic(rest);
        else if (verb == "topic") appendStatus(current().topic.empty() ? "No topic" : "Topic: " + current().topic);
        else if (verb == "kick" && !first.empty()) { if (!session->kick(first, tail)) appendStatus("Only a room operator can do that"); }
        else if (verb == "list") showRoomList();
        else if (verb == "help") appendStatus(comic_help::kCommands);
        else if (verb == "join") joinRoom(rest);
        else if (verb == "part" || verb == "leave") session->part(first);
        else if (verb == "nick") session->raw("NICK " + rest);
        else if (verb == "quote" || verb == "raw") session->raw(rest);
        else session->raw(g_ascii_strup(verb.c_str(), -1) + (rest.empty() ? "" : " " + rest));
    }

    // --- connection
    void write(std::string_view bytes) {
        outgoing.emplace_back(bytes);
        flush();
    }
    void flush() {
        if (writing || outgoing.empty() || !connection) return;
        writing = true;
        // Everything waiting goes out in one write.
        if (outgoing.size() > 1) {
            std::string joined;
            std::size_t total = 0;
            for (const auto& piece : outgoing) total += piece.size();
            joined.reserve(total);
            for (auto& piece : outgoing) {
                joined += piece;
                std::fill(piece.begin(), piece.end(), '\0');
            }
            outgoing.clear();
            outgoing.push_back(std::move(joined));
        }
        GOutputStream* out = g_io_stream_get_output_stream(G_IO_STREAM(connection));
        g_output_stream_write_all_async(out, outgoing.front().data(), outgoing.front().size(), G_PRIORITY_DEFAULT, cancel,
            +[](GObject* stream, GAsyncResult* result, gpointer self) {
                GError* error = nullptr;
                gsize written = 0;
                const bool ok = g_output_stream_write_all_finish(G_OUTPUT_STREAM(stream), result, &written, &error);
                if (!ok && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(error); return; }
                auto* w = static_cast<ChatWindow*>(self);
                w->writing = false;
                if (!ok) {
                    w->lost(error ? error->message : "Could not send");
                    g_clear_error(&error);
                    return;
                }
                w->outgoing.pop_front();
                w->flush();
            }, this);
    }
    void read() {
        if (!connection) return;
        GInputStream* in = g_io_stream_get_input_stream(G_IO_STREAM(connection));
        g_input_stream_read_bytes_async(in, kReadSize, G_PRIORITY_DEFAULT, cancel,
            +[](GObject* stream, GAsyncResult* result, gpointer self) {
                GError* error = nullptr;
                GBytes* bytes = g_input_stream_read_bytes_finish(G_INPUT_STREAM(stream), result, &error);
                if (!bytes && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(error); return; }
                auto* w = static_cast<ChatWindow*>(self);
                if (!bytes || g_bytes_get_size(bytes) == 0) {
                    w->lost(error ? error->message : "The server closed the connection");
                    g_clear_error(&error);
                    if (bytes) g_bytes_unref(bytes);
                    return;
                }
                gsize size = 0;
                const auto* data = static_cast<const char*>(g_bytes_get_data(bytes, &size));
                if (w->session) w->session->receive(std::string_view(data, size));
                g_bytes_unref(bytes);
                if (w->drain()) w->read();
            }, this);
    }
    static constexpr gsize kReadSize = 64 * 1024;
    // Takes what else has already arrived without another trip through the
    // main loop, up to a limit so the window keeps drawing. False when the
    // connection ended.
    bool drain() {
        std::vector<char> buffer(kReadSize);
        for (int round = 0; round < 8 && connection && session; ++round) {
            GInputStream* in = g_io_stream_get_input_stream(G_IO_STREAM(connection));
            if (!G_IS_POLLABLE_INPUT_STREAM(in)) break;
            GError* error = nullptr;
            const gssize count = g_pollable_input_stream_read_nonblocking(G_POLLABLE_INPUT_STREAM(in), buffer.data(),
                                                                         buffer.size(), cancel, &error);
            if (count > 0) { session->receive(std::string_view(buffer.data(), gsize(count))); continue; }
            if (count < 0 && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK)) { g_error_free(error); break; }
            if (count < 0 && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(error); return false; }
            lost(error ? error->message : "The server closed the connection");
            g_clear_error(&error);
            return false;
        }
        return true;
    }
    void lost(const std::string& reason) {
        cancelCompose(false);
        typists.clear();
        typingActive = false;
        refreshTyping();
        const auto rooms = session ? session->rooms() : std::vector<std::string>{};
        const bool live = session && session->wasReady();
        endCall();
        if (session) session->disconnected(reason);
        if (scripts) scripts->disconnected();
        closeConnection();
        updateTitle();
        refreshMembers();
        connectionEnded(rooms, live);
    }
    void closeConnection() {
        endProtected();
        if (cancel) { g_cancellable_cancel(cancel); g_clear_object(&cancel); }
        if (connection) { g_io_stream_close(G_IO_STREAM(connection), nullptr, nullptr); g_clear_object(&connection); }
        g_clear_object(&client);
        outgoing.clear();
        writing = false;
        if (tlsLabel) gtk_label_set_text(GTK_LABEL(tlsLabel), "");
        if (lagLabel) gtk_label_set_text(GTK_LABEL(lagLabel), "");
    }
    void tune(GSocketConnection* made) {
        GSocket* socket = g_socket_connection_get_socket(made);
        g_socket_set_keepalive(socket, TRUE);
        g_socket_set_option(socket, IPPROTO_TCP, TCP_NODELAY, 1, nullptr);
#ifdef TCP_KEEPIDLE
        g_socket_set_option(socket, IPPROTO_TCP, TCP_KEEPIDLE, 60, nullptr);
#endif
#ifdef TCP_KEEPINTVL
        g_socket_set_option(socket, IPPROTO_TCP, TCP_KEEPINTVL, 15, nullptr);
#endif
#ifdef TCP_KEEPCNT
        g_socket_set_option(socket, IPPROTO_TCP, TCP_KEEPCNT, 4, nullptr);
#endif
    }
    IrcSession::Events sessionEvents() {
        IrcSession::Events e;
        e.send = [this](std::string_view bytes) { write(bytes); };
        e.status = [this](const std::string& text) { appendStatus(text); };
        e.secured = [this](const std::string& protection, bool verified, bool pq) {
            const bool pinned = session && session->pinnedCertificate();
            std::string label = !verified ? "TLS not verified" : pinned ? "TLS verified (trusted certificate)" : "TLS verified";
            if (pq) label += " · post-quantum";
            std::string tip = protection;
            if (session && !session->serverFingerprint().empty())
                tip += std::string(verified ? "\nServer certificate SHA-256:\n" : "\nThe server certificate was NOT checked. "
                       "Compare this SHA-256 fingerprint with one the server operator gave you:\n") + session->serverFingerprint();
            if (session && !session->clientFingerprint().empty()) {
                label += " · client certificate";
                tip += "\nClient certificate SHA-256 (CertFP):\n" + session->clientFingerprint();
            }
            gtk_label_set_text(GTK_LABEL(tlsLabel), label.c_str());
            gtk_widget_set_tooltip_text(tlsLabel, tip.c_str());
            if (!verified && session)
                appendStatus("Warning: " + server.host + " presented a certificate that was not verified (SHA-256 " +
                             session->serverFingerprint() + "). To trust this server, enter the fingerprint under "
                             "Advanced security › Trusted server certificate in the Connect dialog.");
        };
        e.network = [this](const std::string& name) {
            if (!name.empty()) gtk_label_set_text(GTK_LABEL(statusTabLabel), name.c_str());
            updateTitle();
        };
        e.joined = [this](const std::string& room) { roomJoined(room); };
        e.left = [this](const std::string& room) { roomLeft(room); };
        e.names = [this](const std::vector<std::string>& nicks) {
            Room& room = eventRoom();
            for (const auto& nick : nicks) room.engine->join(nick);
            if (&room == &current()) { pageDirty = true; refreshMembers(); }
            finishCreating(room);
        };
        e.echo = [this](const IrcSession::Events::Echo& line) { echoed(line); };
        e.memberChanged = [this] { refreshMembers(); };
        e.userJoined = [this](const std::string& nick) {
            Room& room = eventRoom();
            room.engine->join(nick);
            touched(room);
            if (&room == &current()) refreshMembers();
        };
        e.userLeft = [this](const std::string& nick, const std::string&) {
            Room& room = eventRoom();
            room.engine->leave(nick);
            if (&room == &current()) refreshMembers();
        };
        e.kicked = [this](const std::string&, const std::string& nick, const std::string&) {
            Room& room = eventRoom();
            room.engine->leave(nick);
            if (&room == &current()) refreshMembers();
        };
        e.modeChanged = [this](const std::string&, const std::string&) {
            if (&eventRoom() == &current()) refreshMembers();
        };
        e.renamed = [this](const std::string& from, const std::string& to) {
            // A new name shows in every room that person is in, and on their query.
            for (auto& room : rooms) {
                const auto members = room->engine->members();
                const bool there = std::any_of(members.begin(), members.end(), [&](const std::string& nick) {
                    return g_ascii_strcasecmp(nick.c_str(), from.c_str()) == 0;
                });
                if (there) room->engine->rename(from, to);
            }
            if (const int at = queryAt(from); at >= 0 && queryAt(to) < 0) {
                queries[size_t(at)]->nick = to;
                updateQueryTab(*queries[size_t(at)]);
            }
            pageDirty = true;
            refreshMembers();
            updateTitle();
        };
        e.message = [this](const std::string& nick, const std::string& text, bool action, bool self) {
            Room& room = eventRoom();
            const std::string id = session ? session->messageId() : std::string();
            const std::string parent = session ? session->replyTo() : std::string();
            if (action) {
                room.engine->addAction(nick, text, id);
                appendLine(room, id, nick, text, true, parent);
            } else {
                room.engine->addMessage(nick, text, id);
                if (text.rfind("# Appears as ", 0) != 0) {
                    const std::string plain = room.engine->plainText(text);
                    appendLine(room, id, nick, withoutPose(text), false, parent);
                    if (!self && notifyOn("mentions") && mentionsMe(plain))
                        alertUser(nick + " in " + room.name, plain);
                }
            }
            touched(room);
        };
        e.closed = [this](const std::string&) {
            const auto rooms = session ? session->rooms() : std::vector<std::string>{};
            const bool live = session && session->wasReady();
            endCall();
            closeConnection();
            connectionEnded(rooms, live);
        };
        e.edited = [this](const std::string& nick, const std::string& id, const std::string& text) {
            Room& room = eventRoom();
            const auto it = room.lines.find(id);
            if (it != room.lines.end() && g_ascii_strcasecmp(it->second.who.c_str(), nick.c_str()) == 0 && !it->second.removed) {
                it->second.text = withoutPose(text);
                it->second.edited = true;
                renderLine(room, it->second);
            }
            if (room.engine->editMessage(id, nick, text) && &room == &current()) pageDirty = true;
        };
        e.reaction = [this](const std::string& nick, const std::string& id, const std::string& emoji, bool add) {
            Room& room = eventRoom();
            const auto it = room.lines.find(id);
            if (it == room.lines.end() || it->second.removed) return;
            auto& people = it->second.reactions[emoji];
            if (add) { if (people.size() < 512) people.insert(lowered(nick)); }
            else people.erase(lowered(nick));
            if (people.empty()) it->second.reactions.erase(emoji);
            if (it->second.reactions.size() > 32) it->second.reactions.erase(std::prev(it->second.reactions.end()));
            renderLine(room, it->second);
            if (add && session && lowered(nick) != lowered(session->nick()))
                gtk_label_set_text(GTK_LABEL(statusLabel), (nick + " reacted " + emoji + " to " + quoteOf(it->second)).c_str());
        };
        e.removed = [this](const std::string& id) {
            Room& room = eventRoom();
            if (const auto it = room.lines.find(id); it != room.lines.end()) {
                it->second.removed = true;
                it->second.reactions.clear();
                renderLine(room, it->second);
            }
            if (g_ascii_strcasecmp(editingId.c_str(), id.c_str()) == 0 || replyTo == id) cancelCompose(true);
            room.engine->removeMessage(id);
            if (secure) secure->discard(id);
            if (&room == &current()) pageDirty = true;
        };
        e.typing = [this](const std::string& nick, bool active) {
            if (session && g_ascii_strcasecmp(session->eventRoom().c_str(), current().name.c_str()) == 0)
                noteTyping(nick, active);
        };
        e.secondFactor = [this](const std::string& account) {
            const unsigned id = connectionId;
            askText("Two-Factor Sign-In", "Enter the code from your authenticator app for " + account + ".", false,
                [this, id](std::optional<std::string> code) {
                    if (!session || id != connectionId || !session->waitingForSecondFactor()) return;
                    if (!code) {
                        userClosed = true;  // cancelled: do not connect again
                        session->cancelSecondFactor();
                        return;
                    }
                    std::string digits;
                    for (char c : *code) if (c != ' ' && c != '-') digits += c;
                    if (!session->submitSecondFactor(digits)) {
                        appendStatus("A two-factor code is 6 to 8 digits");
                        userClosed = true;
                        session->cancelSecondFactor();
                    }
                    std::fill(digits.begin(), digits.end(), '\0');
                });
        };
        e.history = [this](const std::vector<ircv3::HistoryEntry>& entries) {
            Room& room = eventRoom();
            if (secure && session && g_ascii_strcasecmp(session->eventRoom().c_str(), session->channel().c_str()) == 0)
                secure->history(entries);
            room.engine->prependHistory(entries);
            GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(room.text));
            GtkTextIter at;
            gtk_text_buffer_get_start_iter(buffer, &at);
            // Marks of the first line already there must move down with it.
            std::vector<GtkTextMark*> first;
            GSList* marks = gtk_text_iter_get_marks(&at);
            for (GSList* m = marks; m; m = m->next)
                if (const char* name = gtk_text_mark_get_name(GTK_TEXT_MARK(m->data)); name && std::strncmp(name, "m:", 2) == 0)
                    first.push_back(GTK_TEXT_MARK(m->data));
            g_slist_free(marks);
            bool any = false;
            for (const auto& entry : entries) {
                if (entry.text.rfind("# Appears as ", 0) == 0 || comic_data::is_backdrop(entry.text)) continue;
                Room::Line line;
                line.who = entry.sender;
                if (GDateTime* when = g_date_time_new_from_iso8601(entry.time.c_str(), nullptr)) {
                    GDateTime* local = g_date_time_to_local(when);
                    line.stamp = clockNow(local);
                    g_date_time_unref(local);
                    g_date_time_unref(when);
                }
                line.text = entry.text;
                if (line.text.rfind("\001ACTION ", 0) == 0) {
                    line.text = line.text.substr(8);
                    if (!line.text.empty() && line.text.back() == '\001') line.text.pop_back();
                    line.action = true;
                } else {
                    line.text = withoutPose(line.text);
                }
                writeLine(buffer, &at, line);
                gtk_text_buffer_insert(buffer, &at, "\n", 1);
                any = true;
            }
            if (any) {
                insertTagged(buffer, &at, "— earlier messages above —\n", "muted");
                for (GtkTextMark* mark : first) gtk_text_buffer_move_mark(buffer, mark, &at);
            }
            pageDirty = true;
        };
        e.policy = [this](const std::string& room, ircv3::RoomEncryption encryption) {
            if (!session || room.empty() || !session->onyx()) return;
            if (encryption == ircv3::RoomEncryption::required) {
                const std::string why = session->speechBlocked();
                const int at = roomAt(room);
                if (at >= 0) append(rooms[size_t(at)]->text, why);
                appendStatus(why);
            }
            if (call && !callAllowed()) endCall("Left the call: the room's policy changed");
        };
        e.line = [this](const ircv3::Message& m) {
            if (session && (secure || protectedUsable())) bridge().receive(m, session->nick());
            if (!call || !session) return;
            const std::string owner = m.prefix.substr(0, m.prefix.find('!'));
            const bool accountChanged =
                ((m.command == "900" || m.command == "901") && m.prefix == session->serverName()) ||
                (m.command == "ACCOUNT" && g_ascii_strcasecmp(owner.c_str(), session->nick().c_str()) == 0);
            if (accountChanged || !callAllowed()) { endCall("Left the call"); return; }
            call->receive(m);
        };
        e.announce = [this] { return textMode ? std::string() : eventRoom().engine->announcement(); };
        e.character = [this] { return textMode ? std::string() : eventRoom().engine->characterName(); };
        e.profile = [] { return configString("profile", "text"); };
        e.profileArrived = [this](const std::string& nick, const std::string& profile) {
            appendRoom(nick + "'s profile:  " + profile);
        };
        e.operatorChanged = [this](bool isOperator) { setActionEnabled("sync-backdrop", isOperator); };
        e.privateMessage = [this](const std::string& from, const std::string& text, bool action) {
            privateLine(from, text, action, false);
            if (notifyOn("private")) alertUser("Private message from " + from, engine->plainText(text));
        };
        e.topicSet = [this](const std::string& name, const std::string& setter, long long when) {
            const int at = roomAt(name);
            if (at < 0) return;
            Room& room = *rooms[size_t(at)];
            room.topicBy = "Set by " + setter;
            if (when > 0)
                if (GDateTime* time = g_date_time_new_from_unix_local(when)) {
                    gchar* text = g_date_time_format(time, "%a %-d %b %Y at %H:%M");
                    room.topicBy += std::string(" on ") + text;
                    g_free(text);
                    g_date_time_unref(time);
                }
            showTopicOf(room);
        };
        e.lag = [this](int milliseconds) {
            gtk_label_set_text(GTK_LABEL(lagLabel), ("Lag " + std::to_string(milliseconds) + " ms").c_str());
        };
        e.topic = [this](const std::string& setter, const std::string& text) {
            Room& room = eventRoom();
            room.topic = text;
            showTopicOf(room);
            if (!setter.empty()) touched(room);
            if (properties && properties->topic &&
                g_ascii_strcasecmp(properties->room.c_str(), room.name.c_str()) == 0) {
                gtk_editable_set_text(GTK_EDITABLE(properties->topic), text.c_str());
                properties->topicWas = text;
            }
        };
        e.listBegin = [this] { roomListBegin(); };
        e.listEntry = [this](const std::string& room, int people, const std::string& topic) { roomListAdd(room, people, topic); };
        e.listEnd = [this] { roomListEnd(); };
        e.roomModes = [this](const std::string& room, const std::string& modes, const std::vector<std::string>& arguments) {
            roomModes(room, modes, arguments);
        };
        e.away = [this](bool away) { setAwayState(away); };
        e.watched = [this](const std::string& nick, bool isOnline) { watchChanged(nick, isOnline); };
        e.backdrop = [this](const std::string& who, const std::string& backdrop) {
            const std::string title = comic_data::backdrop_title(backdrop);
            Room& room = eventRoom();
            if (!room.engine->setRoomBackdrop(backdrop)) {
                appendStatus((who.empty() ? room.name : who) + " uses the backdrop " + title +
                             ", which your art doesn't have");
                return;
            }
            if (!who.empty()) append(room.text, who + " changed the room's backdrop to " + title);
            touched(room);
        };
        return e;
    }

    // --- actions
    void addActions();
    void addFavorite() {
        if (!session || !session->registered()) return;
        auto list = loadServers("favorites");
        SavedServer favorite = server;
        favorite.channel = session->channel();
        list.push_back(favorite);
        saveServers(list, "favorites");
        appendStatus("Added " + (favorite.channel.empty() ? favorite.host : favorite.channel) + " to your favorites");
    }
public:
    // Text mode is a regular IRC client in the text theme: no character, no
    // wheel, no balloons, a narrow member list.
    void applyTextTheme() {
        // GTK's light or dark first: "auto" takes its colours from it.
        if (configString("view", "text-theme", "auto") != "auto")
            g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", gboolean(currentTextTheme().dark), nullptr);
        else applyTheme(configString("view", "theme", "system"));
        loadTextCss();
        colourText();
        styleTextWindow(statusView);
        for (auto& room : rooms) styleTextWindow(room->text);
        for (auto& query : queries) styleTextWindow(query->view);
        gtk_widget_add_css_class(window, "cc-app");
        setDark(currentTextTheme().dark);  // the comic pages follow
        pageDirty = true;
        gtk_widget_set_visible(previewBox, !textMode);
        gtk_widget_set_visible(typingLabel, *gtk_label_get_text(GTK_LABEL(typingLabel)));
        gtk_widget_set_size_request(memberPane, textMode ? 180 : 230, -1);
        const int width = gtk_widget_get_width(window) > 0 ? gtk_widget_get_width(window) : 1120;
        gtk_paned_set_position(GTK_PANED(split), width - (textMode ? 180 : 260));
        updateTitle();
        refreshMembers();
    }
private:
    void setTextMode(bool on) {
        textMode = on;
        setConfigString("view", "text-mode", on ? "1" : "0");
        for (auto& room : rooms) gtk_stack_set_visible_child_name(GTK_STACK(room->stack), on ? "text" : "comic");
        applyTextTheme();
        gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), gtk_notebook_page_num(GTK_NOTEBOOK(tabs), roomStack));
        pageDirty = true;
    }
    void openArtPicker(bool focusBackdrop);
    void chooseFromList(const char* title, const std::vector<std::string>& choices, void (*apply)(ChatWindow*, const std::string&));
public:
    static void applyNames(ComicEngine& art) {
        art.setNames(std::atoi(configString("view", "name-place", "0").c_str()),
                     configString("view", "name-colour", "1") == "1", configString("view", "name-time", "0") == "1");
    }
    void namesChanged() { forEachEngine([](ComicEngine& art) { applyNames(art); }); pageDirty = true; }
    void setBubbles(int style) { forEachEngine([&](ComicEngine& art) { art.setBubbleStyle(style); }); }
    void setPanelColumns(int columns) { panelColumns = columns; forEachEngine([&](ComicEngine& art) { art.setPanelColumns(columns); }); }
    void setPanelSize(int size) { panelSize = size; forEachEngine([&](ComicEngine& art) { art.setPanelSize(size); }); }
    void setDark(bool dark) { darkPage = dark; forEachEngine([&](ComicEngine& art) { art.setDark(dark, currentTextTheme().background); }); refreshPreview(); }
    void selfTestShots();
};

// ---------------------------------------------------------------- actions
void ChatWindow::addActions() {
    static const GActionEntry entries[] = {
        {"connect", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showConnectDialog(); }, nullptr, nullptr, nullptr, {}},
        {"flood", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showFloodDialog(); }, nullptr, nullptr, nullptr, {}},
        {"scripts", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showScriptsDialog(); }, nullptr, nullptr, nullptr, {}},
        {"profile", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showProfileDialog(); }, nullptr, nullptr, nullptr, {}},
        {"sync-backdrop", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->syncBackdrop(); }, nullptr, nullptr, nullptr, {}},
        {"get-profile", +[](GSimpleAction*, GVariant* nick, gpointer self) {
            if (nick) static_cast<ChatWindow*>(self)->requestProfile(g_variant_get_string(nick, nullptr));
        }, "s", nullptr, nullptr, {}},
        {"script-menu", +[](GSimpleAction*, GVariant* id, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->scripts) w->scripts->runMenu(g_variant_get_int32(id));
        }, "i", nullptr, nullptr, {}},
        {"disconnect", +[](GSimpleAction*, GVariant*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            w->userClosed = true;
            w->reconnectAttempt = 0;
            if (w->reconnectTimer) { w->cancelReconnect(); w->appendStatus("Not connecting again"); }
            if (w->session) { w->session->quit(); w->lost("Disconnected"); }
        }, nullptr, nullptr, nullptr, {}},
        {"room-call", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showCallWindow(); }, nullptr, nullptr, nullptr, {}},
        {"protected-room", +[](GSimpleAction*, GVariant*, gpointer self) {
            static_cast<ChatWindow*>(self)->showProtectedForm(ProtectedBridge::Form::room);
        }, nullptr, nullptr, nullptr, {}},
        {"onyx-devices", +[](GSimpleAction*, GVariant*, gpointer self) {
            static_cast<ChatWindow*>(self)->showProtectedForm(ProtectedBridge::Form::devices);
        }, nullptr, nullptr, nullptr, {}},
        {"message", +[](GSimpleAction*, GVariant* request, gpointer self) {
            if (request) static_cast<ChatWindow*>(self)->messageAction(g_variant_get_string(request, nullptr));
        }, "s", nullptr, nullptr, {}},
        {"older", +[](GSimpleAction*, GVariant*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (!w->inRoom()) { w->appendStatus("Join a room first"); return; }
            if (!w->session->historyAvailable()) w->appendStatus("This server does not keep room history");
            else if (!w->session->requestHistory()) w->appendStatus("No older messages to load yet");
        }, nullptr, nullptr, nullptr, {}},
        {"mark-read", +[](GSimpleAction*, GVariant*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (!w->inRoom()) { w->appendStatus("Join a room first"); return; }
            if (w->session->markRead()) w->appendStatus("Marked " + w->session->channel() + " read");
            else w->appendStatus("Read markers need an account on a server that keeps them, and a message to mark");
        }, nullptr, nullptr, nullptr, {}},
        {"query", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->askQuery(); }, nullptr, nullptr, nullptr, {}},
        {"format", +[](GSimpleAction*, GVariant* what, gpointer self) {
            if (what) static_cast<ChatWindow*>(self)->format(g_variant_get_string(what, nullptr));
        }, "s", nullptr, nullptr, {}},
        {"text-color", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showTextColor(); }, nullptr, nullptr, nullptr, {}},
        {"comic-font", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->chooseComicFont(); }, nullptr, nullptr, nullptr, {}},
        {"save-pdf", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->saveComicPdf(); }, nullptr, nullptr, nullptr, {}},
        {"print", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->printComic(); }, nullptr, nullptr, nullptr, {}},
        {"clear-favorites", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->clearFavorites(); }, nullptr, nullptr, nullptr, {}},
        {"member-list", nullptr, nullptr, "true", +[](GSimpleAction*, GVariant* value, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            w->showPart("member-list", "member-list", w->memberPane, g_variant_get_boolean(value));
        }, {}},
        {"status-bar", nullptr, nullptr, "true", +[](GSimpleAction*, GVariant* value, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            w->showPart("status-bar", "status-bar", w->statusBox, g_variant_get_boolean(value));
        }, {}},
        {"share-typing", nullptr, nullptr, "true", +[](GSimpleAction* action, GVariant* value, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            w->shareTyping = g_variant_get_boolean(value);
            g_simple_action_set_state(action, value);
            setConfigString("chat", "typing", w->shareTyping ? "1" : "0");
            if (!w->shareTyping && w->typingActive && w->session) w->session->sendTyping(false);
            w->typingActive = false;
        }, {}},
        {"join", +[](GSimpleAction*, GVariant*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (!w->session || !w->session->registered()) { w->appendStatus("Connect to a server first"); return; }
            gtk_editable_set_text(GTK_EDITABLE(w->input), "/join #");
            gtk_widget_grab_focus(w->input);
            gtk_editable_set_position(GTK_EDITABLE(w->input), -1);
        }, nullptr, nullptr, nullptr, {}},
        {"leave", +[](GSimpleAction*, GVariant*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            if (w->session) w->session->part();
        }, nullptr, nullptr, nullptr, {}},
        {"room-list", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showRoomList(); }, nullptr, nullptr, nullptr, {}},
        {"room-properties", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showRoomProperties(); }, nullptr, nullptr, nullptr, {}},
        {"create-room", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->askCreateRoom(); }, nullptr, nullptr, nullptr, {}},
        {"member", +[](GSimpleAction*, GVariant* request, gpointer self) {
            if (request) static_cast<ChatWindow*>(self)->memberAction(g_variant_get_string(request, nullptr));
        }, "s", nullptr, nullptr, {}},
        {"away", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->toggleAway(); }, nullptr, "false", nullptr, {}},
        {"notifications", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showNotifications(); }, nullptr, nullptr, nullptr, {}},
        {"help", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showHelp(); }, nullptr, nullptr, nullptr, {}},
        {"commands", +[](GSimpleAction*, GVariant*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            w->appendStatus(comic_help::kCommands);
            gtk_notebook_set_current_page(GTK_NOTEBOOK(w->tabs), 0);
        }, nullptr, nullptr, nullptr, {}},
        {"report-problem", +[](GSimpleAction*, GVariant*, gpointer self) {
            GtkUriLauncher* launcher = gtk_uri_launcher_new(COMIC_CHAT_ISSUES_URL);
            gtk_uri_launcher_launch(launcher, GTK_WINDOW(static_cast<ChatWindow*>(self)->window), nullptr, nullptr, nullptr);
            g_object_unref(launcher);
        }, nullptr, nullptr, nullptr, {}},
        {"edit-cut", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->editAction("clipboard.cut"); }, nullptr, nullptr, nullptr, {}},
        {"edit-copy", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->editAction("clipboard.copy"); }, nullptr, nullptr, nullptr, {}},
        {"edit-paste", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->editAction("clipboard.paste"); }, nullptr, nullptr, nullptr, {}},
        {"edit-select-all", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->editAction("selection.select-all"); }, nullptr, nullptr, nullptr, {}},
        {"find", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->showFind(); }, nullptr, nullptr, nullptr, {}},
        {"save-transcript", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->saveTranscript(); }, nullptr, nullptr, nullptr, {}},
        {"comic", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->setTextMode(false); }, nullptr, nullptr, nullptr, {}},
        {"text", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->setTextMode(true); }, nullptr, nullptr, nullptr, {}},
        {"status-tab", +[](GSimpleAction*, GVariant*, gpointer self) {
            gtk_notebook_set_current_page(GTK_NOTEBOOK(static_cast<ChatWindow*>(self)->tabs), 0);
        }, nullptr, nullptr, nullptr, {}},
        {"room-tab", +[](GSimpleAction*, GVariant*, gpointer self) {
            auto* w = static_cast<ChatWindow*>(self);
            w->activateRoom(w->active, true);
        }, nullptr, nullptr, nullptr, {}},
        {"add-favorite", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->addFavorite(); }, nullptr, nullptr, nullptr, {}},
        {"art-picker", +[](GSimpleAction*, GVariant*, gpointer self) {
            static_cast<ChatWindow*>(self)->openArtPicker(false);
        }, nullptr, nullptr, nullptr, {}},
        {"character", +[](GSimpleAction*, GVariant*, gpointer self) {
            static_cast<ChatWindow*>(self)->openArtPicker(false);
        }, nullptr, nullptr, nullptr, {}},
        {"backdrop", +[](GSimpleAction*, GVariant*, gpointer self) {
            static_cast<ChatWindow*>(self)->openArtPicker(true);
        }, nullptr, nullptr, nullptr, {}},
        {"install-art", +[](GSimpleAction*, GVariant*, gpointer self) { static_cast<ChatWindow*>(self)->installArt(); }, nullptr, nullptr, nullptr, {}},
    };
    g_action_map_add_action_entries(G_ACTION_MAP(window), entries, G_N_ELEMENTS(entries), this);
    setActionEnabled("sync-backdrop", false);  // until you are a room operator
    using Toggle = std::pair<const char*, bool>;
    for (const auto& [action, on] : {Toggle{"member-list", configString("view", "member-list", "1") != "0"},
                                     Toggle{"status-bar", configString("view", "status-bar", "1") != "0"},
                                     Toggle{"share-typing", shareTyping}})
        if (GAction* a = g_action_map_lookup_action(G_ACTION_MAP(window), action))
            g_simple_action_set_state(G_SIMPLE_ACTION(a), g_variant_new_boolean(on));
    engine->setComicFont(fontFamily, fontPoints);
    const std::string character = configString("view", "character");
    if (!character.empty()) engine->selectLocalAvatar(character);
    const std::string backdrop = configString("view", "backdrop");
    if (!backdrop.empty()) engine->setBackdrop(backdrop);
}

void ChatWindow::openArtPicker(bool focusBackdrop) {
    forEachEngine([](ComicEngine& art) { art.refreshArt(); });
    GtkWidget* dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), "Character & Background");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 740, 560);

    struct State {
        ChatWindow* win;
        GtkWidget *dialog, *picture, *caption, *charSearch, *bgSearch, *charList, *bgList, *mood;
        std::vector<std::string> allAvatars, allBackdrops, filtAvatars, filtBackdrops;
        std::string avatar, backdrop;
        int emotion = -1;
        bool updating = false;
        void updatePreview() {
            if (!win || !win->engine) return;
            if (GdkTexture* tex = textureOf(win->engine->scenePreview(avatar, backdrop, emotion, 440, 230, 2.0))) {
                gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(tex));
                g_object_unref(tex);
            }
            const std::string label = avatar + " in " + backdrop;
            gtk_label_set_text(GTK_LABEL(caption), label.c_str());
        }
        static bool containsCI(const std::string& hay, const std::string& needle) {
            if (needle.empty()) return true;
            std::string a = hay, b = needle;
            for (char& c : a) c = char(g_ascii_tolower(c));
            for (char& c : b) c = char(g_ascii_tolower(c));
            return a.find(b) != std::string::npos;
        }
        void refill() {
            updating = true;
            const std::string aq = gtk_editable_get_text(GTK_EDITABLE(charSearch));
            const std::string bq = gtk_editable_get_text(GTK_EDITABLE(bgSearch));
            filtAvatars.clear();
            filtBackdrops.clear();
            for (const auto& a : allAvatars) if (containsCI(a, aq)) filtAvatars.push_back(a);
            for (const auto& b : allBackdrops) if (containsCI(b, bq)) filtBackdrops.push_back(b);
            while (GtkWidget* child = gtk_widget_get_first_child(charList)) gtk_list_box_remove(GTK_LIST_BOX(charList), child);
            while (GtkWidget* child = gtk_widget_get_first_child(bgList)) gtk_list_box_remove(GTK_LIST_BOX(bgList), child);
            GtkListBoxRow* selA = nullptr;
            for (const auto& a : filtAvatars) {
                GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
                if (GdkTexture* tex = textureOf(win->engine->character(a, -1, 28, 28, 2.0, 0xfff4eedd))) {
                    GtkWidget* img = gtk_image_new_from_paintable(GDK_PAINTABLE(tex));
                    gtk_image_set_pixel_size(GTK_IMAGE(img), 28);
                    gtk_box_append(GTK_BOX(row), img);
                    g_object_unref(tex);
                }
                GtkWidget* lbl = gtk_label_new(a.c_str());
                gtk_label_set_xalign(GTK_LABEL(lbl), 0);
                gtk_box_append(GTK_BOX(row), lbl);
                gtk_list_box_append(GTK_LIST_BOX(charList), row);
            }
            for (size_t i = 0; i < filtAvatars.size(); ++i)
                if (filtAvatars[i] == avatar) { selA = gtk_list_box_get_row_at_index(GTK_LIST_BOX(charList), int(i)); break; }
            if (selA) gtk_list_box_select_row(GTK_LIST_BOX(charList), selA);
            for (size_t i = 0; i < filtBackdrops.size(); ++i) {
                GtkWidget* lbl = gtk_label_new(filtBackdrops[i].c_str());
                gtk_label_set_xalign(GTK_LABEL(lbl), 0);
                gtk_widget_set_margin_start(lbl, 8);
                gtk_list_box_append(GTK_LIST_BOX(bgList), lbl);
                if (filtBackdrops[i] == backdrop)
                    gtk_list_box_select_row(GTK_LIST_BOX(bgList), gtk_list_box_get_row_at_index(GTK_LIST_BOX(bgList), int(i)));
            }
            updating = false;
        }
    };
    auto* st = new State{};
    st->win = this;
    st->dialog = dialog;
    st->allAvatars = engine->avatars();
    st->allBackdrops = engine->backdrops();
    st->avatar = engine->localAvatar();
    st->backdrop = engine->backdrop();
    g_object_set_data_full(G_OBJECT(dialog), "art-picker", st, +[](gpointer p) { delete static_cast<State*>(p); });

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    for (auto fn : {gtk_widget_set_margin_start, gtk_widget_set_margin_end, gtk_widget_set_margin_top, gtk_widget_set_margin_bottom})
        fn(root, 12);
    st->picture = gtk_picture_new();
    gtk_widget_set_size_request(st->picture, 440, 230);
    gtk_widget_set_halign(st->picture, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(root), st->picture);
    st->caption = gtk_label_new("");
    gtk_box_append(GTK_BOX(root), st->caption);

    GtkWidget* controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(controls, GTK_ALIGN_CENTER);
    const char* moods[] = {"Neutral", "Happy", "Laugh", "Sad", "Angry", "Scared",
                           "Surprised", "Shy", "Scream", "Bored", "Wink", "Shifty", nullptr};
    st->mood = gtk_drop_down_new_from_strings(moods);
    GtkWidget* randomBtn = gtk_button_new_with_label("Randomize");
    gtk_box_append(GTK_BOX(controls), gtk_label_new("Pose:"));
    gtk_box_append(GTK_BOX(controls), st->mood);
    gtk_box_append(GTK_BOX(controls), randomBtn);
    gtk_box_append(GTK_BOX(root), controls);

    GtkWidget* lists = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_vexpand(lists, TRUE);
    auto makeCol = [&](const char* title, const char* placeholder, GtkWidget*& search, GtkWidget*& list) {
        GtkWidget* col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_hexpand(col, TRUE);
        GtkWidget* head = gtk_label_new(title);
        gtk_label_set_xalign(GTK_LABEL(head), 0);
        search = gtk_search_entry_new();
        gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), placeholder);
        list = gtk_list_box_new();
        GtkWidget* sc = gtk_scrolled_window_new();
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), list);
        gtk_widget_set_vexpand(sc, TRUE);
        gtk_box_append(GTK_BOX(col), head);
        gtk_box_append(GTK_BOX(col), search);
        gtk_box_append(GTK_BOX(col), sc);
        gtk_box_append(GTK_BOX(lists), col);
    };
    makeCol("Character", "Filter characters…", st->charSearch, st->charList);
    makeCol("Background", "Filter backgrounds…", st->bgSearch, st->bgList);
    gtk_box_append(GTK_BOX(root), lists);

    GtkWidget* footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* installBtn = gtk_button_new_with_label("Install .avb / .bgb…");
    GtkWidget* spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(spacer, TRUE);
    GtkWidget* cancelBtn = gtk_button_new_with_label("Cancel");
    GtkWidget* applyBtn = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(applyBtn, "suggested-action");
    gtk_box_append(GTK_BOX(footer), installBtn);
    gtk_box_append(GTK_BOX(footer), spacer);
    gtk_box_append(GTK_BOX(footer), cancelBtn);
    gtk_box_append(GTK_BOX(footer), applyBtn);
    gtk_box_append(GTK_BOX(root), footer);

    g_signal_connect(st->charSearch, "search-changed", G_CALLBACK(+[](GtkSearchEntry*, gpointer p) {
        static_cast<State*>(p)->refill();
    }), st);
    g_signal_connect(st->bgSearch, "search-changed", G_CALLBACK(+[](GtkSearchEntry*, gpointer p) {
        static_cast<State*>(p)->refill();
    }), st);
    g_signal_connect(st->charList, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer p) {
        auto* s = static_cast<State*>(p);
        if (s->updating || !row) return;
        const int i = gtk_list_box_row_get_index(row);
        if (i >= 0 && size_t(i) < s->filtAvatars.size()) { s->avatar = s->filtAvatars[size_t(i)]; s->updatePreview(); }
    }), st);
    g_signal_connect(st->bgList, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer p) {
        auto* s = static_cast<State*>(p);
        if (s->updating || !row) return;
        const int i = gtk_list_box_row_get_index(row);
        if (i >= 0 && size_t(i) < s->filtBackdrops.size()) { s->backdrop = s->filtBackdrops[size_t(i)]; s->updatePreview(); }
    }), st);
    g_signal_connect(st->mood, "notify::selected", G_CALLBACK(+[](GObject* obj, GParamSpec*, gpointer p) {
        auto* s = static_cast<State*>(p);
        s->emotion = int(gtk_drop_down_get_selected(GTK_DROP_DOWN(obj))) - 1;
        s->updatePreview();
    }), st);
    g_signal_connect(randomBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
        auto* s = static_cast<State*>(p);
        if (!s->filtAvatars.empty()) s->avatar = s->filtAvatars[size_t(g_random_int_range(0, gint(s->filtAvatars.size())))];
        if (!s->filtBackdrops.empty()) s->backdrop = s->filtBackdrops[size_t(g_random_int_range(0, gint(s->filtBackdrops.size())))];
        s->refill();
        s->updatePreview();
    }), st);
    g_signal_connect(installBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
        static_cast<State*>(p)->win->installArt();
    }), st);
    g_signal_connect(cancelBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer p) {
        gtk_window_destroy(GTK_WINDOW(static_cast<State*>(p)->dialog));
    }), st);
    auto onApply = +[](GtkButton*, gpointer p) {
        auto* s = static_cast<State*>(p);
        ChatWindow* w = s->win;
        const std::string av = s->avatar;
        const std::string bg = s->backdrop;
        if (!av.empty()) {
            w->forEachEngine([&](ComicEngine& art) { art.selectLocalAvatar(av); });
            if (w->session) w->session->announceCharacter();
            setConfigString("view", "character", av);
        }
        if (!bg.empty()) {
            w->forEachEngine([&](ComicEngine& art) { art.setBackdrop(bg); });
            setConfigString("view", "backdrop", bg);
        }
        w->refreshPreview();
        w->refreshMembers();
        w->pageDirty = true;
        gtk_window_destroy(GTK_WINDOW(s->dialog));
    };
    g_signal_connect(applyBtn, "clicked", G_CALLBACK(onApply), st);

    st->refill();
    st->updatePreview();
    gtk_window_set_child(GTK_WINDOW(dialog), root);
    gtk_window_present(GTK_WINDOW(dialog));
    gtk_widget_grab_focus(focusBackdrop ? st->bgSearch : st->charSearch);
}

void ChatWindow::chooseFromList(const char* title, const std::vector<std::string>& choices,
                                void (*apply)(ChatWindow*, const std::string&)) {
    GtkWidget* dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), title);
    gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 300, 420);
    GtkWidget* list = gtk_list_box_new();
    for (const auto& choice : choices) {
        GtkWidget* label = gtk_label_new(choice.c_str());
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_widget_set_margin_start(label, 8);
        gtk_widget_set_margin_top(label, 4);
        gtk_widget_set_margin_bottom(label, 4);
        gtk_list_box_append(GTK_LIST_BOX(list), label);
    }
    struct Pick { ChatWindow* window; std::vector<std::string> choices; void (*apply)(ChatWindow*, const std::string&); };
    auto* pick = new Pick{this, choices, apply};
    g_object_set_data_full(G_OBJECT(dialog), "pick", pick, +[](gpointer p) { delete static_cast<Pick*>(p); });
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer dialog) {
        auto* p = static_cast<Pick*>(g_object_get_data(G_OBJECT(dialog), "pick"));
        const int index = gtk_list_box_row_get_index(row);
        if (index >= 0 && index < int(p->choices.size())) p->apply(p->window, p->choices[size_t(index)]);
        gtk_window_destroy(GTK_WINDOW(dialog));
    }), dialog);
    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    gtk_window_set_child(GTK_WINDOW(dialog), scroll);
    gtk_window_present(GTK_WINDOW(dialog));
}

// ---------------------------------------------------------------- flood and scripts dialogs
struct FloodLimit {
    const char* label;
    int comic_flood::Settings::*count;
    int comic_flood::Settings::*seconds;
    int most;
};

const FloodLimit kFloodLimits[] = {
    {"Lines from one person", &comic_flood::Settings::lines, &comic_flood::Settings::lineSeconds, 100},
    {"Bytes of text from one person", &comic_flood::Settings::bytes, &comic_flood::Settings::byteSeconds, 100000},
    {"The same line again", &comic_flood::Settings::repeats, &comic_flood::Settings::repeatSeconds, 100},
    {"The same line from several people", &comic_flood::Settings::spam, &comic_flood::Settings::spamSeconds, 100},
    {"CTCP requests from one person", &comic_flood::Settings::ctcps, &comic_flood::Settings::ctcpSeconds, 100},
    {"Nick changes", &comic_flood::Settings::nicks, &comic_flood::Settings::nickSeconds, 100},
    {"Joins and leaves", &comic_flood::Settings::cycles, &comic_flood::Settings::cycleSeconds, 100},
    {"Lines from everyone in the room", &comic_flood::Settings::roomLines, &comic_flood::Settings::roomSeconds, 1000},
};

GtkWidget* modalWindow(GtkWidget* parent, const char* title, int width, int height) {
    GtkWidget* dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), title);
    gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(parent));
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), width, height);
    return dialog;
}

GtkWidget* paddedBox(GtkWidget* dialog) {
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    for (auto margin : {&gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom, &gtk_widget_set_margin_start, &gtk_widget_set_margin_end})
        margin(box, 14);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    return box;
}

GtkWidget* leftLabel(const char* text) {
    GtkWidget* label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    return label;
}

void clearList(GtkWidget* list) {
    while (GtkWidget* child = gtk_widget_get_first_child(list)) gtk_list_box_remove(GTK_LIST_BOX(list), child);
}

void openInDesktop(const std::string& path) {
    gchar* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    if (uri) {
        g_app_info_launch_default_for_uri(uri, nullptr, nullptr);
        g_free(uri);
    }
}

// Asks a yes-or-no question; yes runs then.
void confirm(GtkWidget* parent, const std::string& question, const char* yes, std::function<void()> then) {
    GtkWidget* dialog = modalWindow(parent, "Comic Chat", 360, -1);
    GtkWidget* box = paddedBox(dialog);
    GtkWidget* text = leftLabel(question.c_str());
    gtk_label_set_wrap(GTK_LABEL(text), TRUE);
    gtk_box_append(GTK_BOX(box), text);
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget* no = gtk_button_new_with_mnemonic("_Cancel");
    GtkWidget* go = gtk_button_new_with_mnemonic(yes);
    gtk_box_append(GTK_BOX(buttons), no);
    gtk_box_append(GTK_BOX(buttons), go);
    gtk_box_append(GTK_BOX(box), buttons);
    auto* action = new std::function<void()>(std::move(then));
    g_object_set_data_full(G_OBJECT(dialog), "then", action, +[](gpointer p) { delete static_cast<std::function<void()>*>(p); });
    g_signal_connect_swapped(no, "clicked", G_CALLBACK(gtk_window_destroy), dialog);
    g_signal_connect(go, "clicked", G_CALLBACK(+[](GtkButton*, gpointer dialog) {
        auto* then = static_cast<std::function<void()>*>(g_object_get_data(G_OBJECT(dialog), "then"));
        if (then && *then) (*then)();
        gtk_window_destroy(GTK_WINDOW(dialog));
    }), dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

// Your profile: what others see when they ask for it ("# GetInfo").
void ChatWindow::showProfileDialog() {
    GtkWidget* ask = modalWindow(window, "Your Profile", 440, -1);
    GtkWidget* form = paddedBox(ask);
    GtkWidget* note = leftLabel("People see this when they choose Get Profile on you. Leave it empty for "
                                "Comic Chat's usual line.");
    gtk_label_set_wrap(GTK_LABEL(note), TRUE);
    gtk_box_append(GTK_BOX(form), note);
    GtkWidget* entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(entry), int(comic_data::max_profile));
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), std::string(comic_data::default_profile).c_str());
    gtk_editable_set_text(GTK_EDITABLE(entry), configString("profile", "text").c_str());
    gtk_widget_set_hexpand(entry, TRUE);
    gtk_box_append(GTK_BOX(form), entry);
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget* cancel = gtk_button_new_with_mnemonic("_Cancel");
    GtkWidget* ok = gtk_button_new_with_mnemonic("_Save");
    gtk_widget_add_css_class(ok, "suggested-action");
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), ok);
    gtk_box_append(GTK_BOX(form), buttons);
    g_object_set_data(G_OBJECT(ask), "entry", entry);
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), ask);
    auto save = +[](GtkWidget*, gpointer ask) {
        GtkWidget* entry = GTK_WIDGET(g_object_get_data(G_OBJECT(ask), "entry"));
        std::string text = gtk_editable_get_text(GTK_EDITABLE(entry));
        text.erase(0, std::min(text.find_first_not_of(" \t"), text.size()));
        text.erase(text.find_last_not_of(" \t") + 1);
        setConfigString("profile", "text", text);
        gtk_window_destroy(GTK_WINDOW(ask));
    };
    g_signal_connect(ok, "clicked", G_CALLBACK(save), ask);
    g_signal_connect(entry, "activate", G_CALLBACK(save), ask);
    gtk_window_present(GTK_WINDOW(ask));
}

void ChatWindow::showFloodDialog() {
    struct State {
        ChatWindow* chat;
        GtkWidget* dialog;
        GtkWidget* enabled;
        GtkWidget* pace;
        GtkWidget* limits;
        std::vector<GtkWidget*> spins;
        GtkWidget* list;
        GtkWidget* remove;
        GtkWidget* clear;
        std::vector<std::string> masks;
        guint timer = 0;
        void fill(const comic_flood::Settings& s) {
            gtk_check_button_set_active(GTK_CHECK_BUTTON(enabled), s.enabled);
            gtk_check_button_set_active(GTK_CHECK_BUTTON(pace), s.pace);
            size_t at = 0;
            for (const auto& limit : kFloodLimits) {
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(spins[at++]), s.*limit.count);
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(spins[at++]), s.*limit.seconds);
            }
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(spins[at++]), s.newcomerSeconds);
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(spins[at++]), s.ignoreMinutes);
            gtk_widget_set_sensitive(limits, s.enabled);
        }
        void refresh() {
            clearList(list);
            masks.clear();
            const auto now = comic_flood::Clock::now();
            for (const auto& ignore : chat->flood.ignores(now)) {
                std::string when = "until removed";
                if (ignore.until) {
                    const long long left = std::chrono::duration_cast<std::chrono::seconds>(*ignore.until - now).count();
                    when = left >= 60 ? std::to_string((left + 59) / 60) + " min left" : std::to_string(std::max(left, 0LL)) + " s left";
                }
                GtkWidget* row = leftLabel((ignore.mask + " — " + ignore.reason + " (" + when + ")").c_str());
                gtk_widget_set_margin_start(row, 6);
                gtk_list_box_append(GTK_LIST_BOX(list), row);
                masks.push_back(ignore.mask);
            }
            if (masks.empty()) {
                GtkWidget* none = leftLabel("Nobody is ignored.");
                gtk_widget_set_margin_start(none, 6);
                gtk_list_box_append(GTK_LIST_BOX(list), none);
                gtk_widget_set_sensitive(none, FALSE);
            }
            gtk_widget_set_sensitive(clear, !masks.empty());
            gtk_widget_set_sensitive(remove, FALSE);
        }
    };
    GtkWidget* dialog = modalWindow(window, "Flood Protection", 520, -1);
    auto* state = new State{this, dialog, nullptr, nullptr, nullptr, {}, nullptr, nullptr, nullptr, {}};
    GtkWidget* box = paddedBox(dialog);

    state->enabled = gtk_check_button_new_with_mnemonic("_Ignore people who flood");
    gtk_box_append(GTK_BOX(box), state->enabled);
    GtkWidget* heading = leftLabel(nullptr);
    gtk_label_set_markup(GTK_LABEL(heading), "<b>A flood is</b>");
    gtk_box_append(GTK_BOX(box), heading);
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_margin_start(grid, 12);
    state->limits = grid;
    int row = 0;
    auto spin = [&](int least, int most) {
        GtkWidget* s = gtk_spin_button_new_with_range(least, most, 1);
        state->spins.push_back(s);
        return s;
    };
    for (const auto& limit : kFloodLimits) {
        GtkWidget* label = leftLabel(limit.label);
        gtk_widget_set_hexpand(label, TRUE);
        gtk_grid_attach(GTK_GRID(grid), label, 0, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), spin(1, limit.most), 1, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), gtk_label_new("in"), 2, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), spin(1, 3600), 3, row, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), leftLabel("s"), 4, row, 1, 1);
        ++row;
    }
    gtk_grid_attach(GTK_GRID(grid), leftLabel("Hold back newcomers while the room floods for"), 0, row, 3, 1);
    gtk_grid_attach(GTK_GRID(grid), spin(0, 3600), 3, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), leftLabel("s"), 4, row, 1, 1);
    ++row;
    gtk_grid_attach(GTK_GRID(grid), leftLabel("Ignore a flooder for"), 0, row, 3, 1);
    gtk_grid_attach(GTK_GRID(grid), spin(1, 1440), 3, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), leftLabel("min"), 4, row, 1, 1);
    gtk_box_append(GTK_BOX(box), grid);

    state->pace = gtk_check_button_new_with_mnemonic("_Pace what I send, so the server never drops me for flooding");
    gtk_box_append(GTK_BOX(box), state->pace);

    GtkWidget* ignoredHeading = leftLabel(nullptr);
    gtk_label_set_markup(GTK_LABEL(ignoredHeading), "<b>Ignored now</b>");
    gtk_box_append(GTK_BOX(box), ignoredHeading);
    GtkWidget* ignoreRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    state->list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(state->list), GTK_SELECTION_MULTIPLE);
    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), state->list);
    gtk_widget_set_size_request(scroll, -1, 110);
    gtk_widget_set_hexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(ignoreRow), scroll);
    GtkWidget* ignoreButtons = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    state->remove = gtk_button_new_with_mnemonic("_Remove");
    state->clear = gtk_button_new_with_mnemonic("Remove _All");
    gtk_box_append(GTK_BOX(ignoreButtons), state->remove);
    gtk_box_append(GTK_BOX(ignoreButtons), state->clear);
    gtk_box_append(GTK_BOX(ignoreRow), ignoreButtons);
    gtk_box_append(GTK_BOX(box), ignoreRow);

    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* defaults = gtk_button_new_with_mnemonic("Restore _Defaults");
    GtkWidget* spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(spacer, TRUE);
    GtkWidget* cancel = gtk_button_new_with_mnemonic("_Cancel");
    GtkWidget* ok = gtk_button_new_with_mnemonic("_OK");
    gtk_widget_add_css_class(ok, "suggested-action");
    for (GtkWidget* b : {defaults, spacer, cancel, ok}) gtk_box_append(GTK_BOX(buttons), b);
    gtk_box_append(GTK_BOX(box), buttons);

    state->fill(flood.settings());
    state->refresh();

    g_signal_connect(state->enabled, "toggled", G_CALLBACK(+[](GtkCheckButton* button, gpointer s) {
        gtk_widget_set_sensitive(static_cast<State*>(s)->limits, gtk_check_button_get_active(button));
    }), state);
    g_signal_connect(state->list, "selected-rows-changed", G_CALLBACK(+[](GtkListBox* list, gpointer s) {
        auto* st = static_cast<State*>(s);
        GList* rows = gtk_list_box_get_selected_rows(list);
        gtk_widget_set_sensitive(st->remove, rows != nullptr && !st->masks.empty());
        g_list_free(rows);
    }), state);
    g_signal_connect(state->remove, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        GList* rows = gtk_list_box_get_selected_rows(GTK_LIST_BOX(st->list));
        for (GList* item = rows; item; item = item->next) {
            const int index = gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(item->data));
            if (index >= 0 && index < int(st->masks.size())) st->chat->flood.unignore(st->masks[size_t(index)]);
        }
        g_list_free(rows);
        st->refresh();
    }), state);
    g_signal_connect(state->clear, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        st->chat->flood.clearIgnores();
        st->refresh();
    }), state);
    g_signal_connect(defaults, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        static_cast<State*>(s)->fill(comic_flood::Settings{});
    }), state);
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), dialog);
    g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        comic_flood::Settings settings = st->chat->flood.settings();
        settings.enabled = gtk_check_button_get_active(GTK_CHECK_BUTTON(st->enabled));
        settings.pace = gtk_check_button_get_active(GTK_CHECK_BUTTON(st->pace));
        size_t at = 0;
        auto value = [&] { return gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(st->spins[at++])); };
        for (const auto& limit : kFloodLimits) {
            settings.*limit.count = value();
            settings.*limit.seconds = value();
        }
        settings.newcomerSeconds = value();
        settings.ignoreMinutes = value();
        st->chat->flood.settings() = comic_flood::load(comic_flood::save(settings));
        st->chat->saveFlood();
        gtk_window_destroy(GTK_WINDOW(st->dialog));
    }), state);
    state->timer = g_timeout_add_seconds(1, +[](gpointer s) -> gboolean {
        static_cast<State*>(s)->refresh();
        return G_SOURCE_CONTINUE;
    }, state);
    g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer s) {
        auto* st = static_cast<State*>(s);
        if (st->timer) g_source_remove(st->timer);
        delete st;
    }), state);
    gtk_window_present(GTK_WINDOW(dialog));
}

void ChatWindow::showScriptsDialog() {
    if (!scripts) return;
    struct Row {
        std::string name;
        GtkWidget* check;
        GtkWidget* language;
        GtkWidget* status;
    };
    struct State {
        ChatWindow* chat;
        GtkWidget* dialog;
        GtkWidget* list;
        GtkWidget* log;
        std::vector<GtkWidget*> needSelection;
        std::vector<Row> rows;
        bool filling = false;
        guint timer = 0;
        comic_script::Manager& manager() { return *chat->scripts; }
        std::string selected() {
            GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(list));
            const int index = row ? gtk_list_box_row_get_index(row) : -1;
            return index >= 0 && index < int(rows.size()) ? rows[size_t(index)].name : std::string();
        }
        void update() {
            const bool any = !selected().empty();
            for (GtkWidget* b : needSelection) gtk_widget_set_sensitive(b, any);
        }
        void refresh() {
            filling = true;
            const auto all = manager().scripts();
            bool same = all.size() == rows.size();
            for (size_t at = 0; same && at < all.size(); ++at) same = all[at].name == rows[at].name;
            if (!same) {
                const std::string chosen = selected();
                clearList(list);
                rows.clear();
                for (const auto& info : all) {
                    GtkWidget* line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
                    gtk_widget_set_margin_start(line, 6);
                    gtk_widget_set_margin_end(line, 6);
                    GtkWidget* check = gtk_check_button_new();
                    GtkWidget* name = leftLabel(info.name.c_str());
                    gtk_widget_set_hexpand(name, TRUE);
                    GtkWidget* language = leftLabel("");
                    gtk_widget_set_size_request(language, 90, -1);
                    GtkWidget* status = leftLabel("");
                    gtk_widget_set_size_request(status, 150, -1);
                    gtk_label_set_ellipsize(GTK_LABEL(status), PANGO_ELLIPSIZE_END);
                    for (GtkWidget* w : {check, name, language, status}) gtk_box_append(GTK_BOX(line), w);
                    gtk_list_box_append(GTK_LIST_BOX(list), line);
                    g_object_set_data_full(G_OBJECT(check), "script", g_strdup(info.name.c_str()), g_free);
                    g_signal_connect(check, "toggled", G_CALLBACK(+[](GtkCheckButton* button, gpointer s) {
                        auto* st = static_cast<State*>(s);
                        if (st->filling) return;
                        const char* script = static_cast<const char*>(g_object_get_data(G_OBJECT(button), "script"));
                        st->manager().setEnabled(script, gtk_check_button_get_active(button));
                        st->refresh();
                    }), this);
                    rows.push_back({info.name, check, language, status});
                    if (info.name == chosen)
                        gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), int(rows.size() - 1)));
                }
            }
            for (size_t at = 0; at < all.size(); ++at) {
                gtk_check_button_set_active(GTK_CHECK_BUTTON(rows[at].check), all[at].enabled);
                gtk_label_set_text(GTK_LABEL(rows[at].language), all[at].language.c_str());
                gtk_label_set_text(GTK_LABEL(rows[at].status), all[at].status.c_str());
            }
            filling = false;
            std::string text;
            for (const auto& line : manager().log()) text += line + "\n";
            GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(log));
            GtkTextIter start, end;
            gtk_text_buffer_get_bounds(buffer, &start, &end);
            gchar* current = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
            if (text != current) {
                gtk_text_buffer_set_text(buffer, text.c_str(), -1);
                gtk_text_buffer_get_end_iter(buffer, &end);
                gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(log), &end, 0, FALSE, 0, 0);
            }
            g_free(current);
            update();
        }
    };
    GtkWidget* dialog = modalWindow(window, "Scripts", 640, 520);
    auto* state = new State{this, dialog, nullptr, nullptr, {}, {}};
    GtkWidget* box = paddedBox(dialog);

    GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_vexpand(top, TRUE);
    state->list = gtk_list_box_new();
    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), state->list);
    gtk_widget_set_hexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(top), scroll);
    GtkWidget* side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget* create = gtk_button_new_with_mnemonic("_New…");
    GtkWidget* edit = gtk_button_new_with_mnemonic("_Edit");
    GtkWidget* reload = gtk_button_new_with_mnemonic("_Reload");
    GtkWidget* reloadAll = gtk_button_new_with_mnemonic("Reload A_ll");
    GtkWidget* remove = gtk_button_new_with_mnemonic("Re_move…");
    GtkWidget* folder = gtk_button_new_with_mnemonic("Open _Folder");
    GtkWidget* gap = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_vexpand(gap, TRUE);
    for (GtkWidget* b : {create, edit, reload, reloadAll, remove, gap, folder}) gtk_box_append(GTK_BOX(side), b);
    gtk_box_append(GTK_BOX(top), side);
    gtk_box_append(GTK_BOX(box), top);
    state->needSelection = {edit, reload, remove};

    GtkWidget* where = leftLabel(("Scripts folder: " + scripts->folder()).c_str());
    gtk_label_set_selectable(GTK_LABEL(where), TRUE);
    gtk_label_set_wrap(GTK_LABEL(where), TRUE);
    gtk_box_append(GTK_BOX(box), where);
    GtkWidget* permsRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    const auto perms = scripts->permissions();
    auto addPerm = [&](const char* label, const char* key, bool initial) {
        GtkWidget* cb = gtk_check_button_new_with_label(label);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(cb), initial);
        g_object_set_data(G_OBJECT(cb), "perm-key", const_cast<char*>(key));
        g_signal_connect(cb, "toggled", G_CALLBACK(+[](GtkCheckButton* btn, gpointer chatPtr) {
            auto* w = static_cast<ChatWindow*>(chatPtr);
            if (!w->scripts) return;
            const auto* k = static_cast<const char*>(g_object_get_data(G_OBJECT(btn), "perm-key"));
            if (k) w->scripts->setPermission(k, gtk_check_button_get_active(btn));
        }), this);
        gtk_box_append(GTK_BOX(permsRow), cb);
    };
    addPerm("Allow outbound sockets (/sock*)", "sockets", perms.sockets);
    addPerm("Allow external programs (/run)", "run", perms.run);
    addPerm("Allow native plugins ($dll)", "dll", perms.nativePlugins);
    gtk_box_append(GTK_BOX(box), permsRow);
    gtk_box_append(GTK_BOX(box), leftLabel("What scripts printed and reported:"));
    state->log = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(state->log), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(state->log), TRUE);
    GtkWidget* logScroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(logScroll), state->log);
    gtk_widget_set_size_request(logScroll, -1, 130);
    gtk_box_append(GTK_BOX(box), logScroll);
    GtkWidget* close = gtk_button_new_with_mnemonic("_Close");
    gtk_widget_set_halign(close, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(box), close);

    g_signal_connect(state->list, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow*, gpointer s) {
        static_cast<State*>(s)->update();
    }), state);
    g_signal_connect(state->list, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow*, gpointer s) {
        auto* st = static_cast<State*>(s);
        if (!st->selected().empty()) openInDesktop(st->manager().path(st->selected()));
    }), state);
    g_signal_connect(edit, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        if (!st->selected().empty()) openInDesktop(st->manager().path(st->selected()));
    }), state);
    g_signal_connect(reload, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        if (!st->selected().empty()) st->manager().reload(st->selected());
        st->refresh();
    }), state);
    g_signal_connect(reloadAll, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        st->manager().reload();
        st->refresh();
    }), state);
    g_signal_connect(remove, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        const std::string name = st->selected();
        if (name.empty()) return;
        ChatWindow* chat = st->chat;
        confirm(st->dialog, "Delete " + name + "? This cannot be undone.", "_Delete", [chat, name] {
            if (!chat->scripts) return;
            chat->scripts->remove(name);
        });
    }), state);
    g_signal_connect(folder, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        g_mkdir_with_parents(st->manager().folder().c_str(), 0700);
        openInDesktop(st->manager().folder());
    }), state);
    g_signal_connect(create, "clicked", G_CALLBACK(+[](GtkButton*, gpointer s) {
        auto* st = static_cast<State*>(s);
        GtkWidget* ask = modalWindow(st->dialog, "New Script", 380, -1);
        GtkWidget* form = paddedBox(ask);
        GtkWidget* grid = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
        gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
        GtkWidget* name = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(name), "such as greeter");
        gtk_widget_set_hexpand(name, TRUE);
        const auto languages = comic_script::languages();
        std::vector<const char*> names;
        for (const auto& l : languages) names.push_back(l.c_str());
        names.push_back(nullptr);
        GtkWidget* language = gtk_drop_down_new_from_strings(names.data());
        gtk_grid_attach(GTK_GRID(grid), leftLabel("Name"), 0, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), name, 1, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), leftLabel("Language"), 0, 1, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), language, 1, 1, 1, 1);
        gtk_box_append(GTK_BOX(form), grid);
        GtkWidget* note = leftLabel("mIRC scripts run inside Comic Chat. Python, JavaScript, Java and Rust "
                                    "scripts run with the language installed on this computer.");
        gtk_label_set_wrap(GTK_LABEL(note), TRUE);
        gtk_box_append(GTK_BOX(form), note);
        GtkWidget* error = leftLabel("");
        gtk_widget_add_css_class(error, "error");
        gtk_box_append(GTK_BOX(form), error);
        GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_halign(buttons, GTK_ALIGN_END);
        GtkWidget* cancel = gtk_button_new_with_mnemonic("_Cancel");
        GtkWidget* ok = gtk_button_new_with_mnemonic("_Create");
        gtk_widget_add_css_class(ok, "suggested-action");
        gtk_box_append(GTK_BOX(buttons), cancel);
        gtk_box_append(GTK_BOX(buttons), ok);
        gtk_box_append(GTK_BOX(form), buttons);
        g_object_set_data(G_OBJECT(ask), "state", st);
        g_object_set_data(G_OBJECT(ask), "name", name);
        g_object_set_data(G_OBJECT(ask), "language", language);
        g_object_set_data(G_OBJECT(ask), "error", error);
        g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), ask);
        auto make = +[](GtkWidget*, gpointer ask) {
            auto* st = static_cast<State*>(g_object_get_data(G_OBJECT(ask), "state"));
            GtkWidget* name = GTK_WIDGET(g_object_get_data(G_OBJECT(ask), "name"));
            GtkWidget* language = GTK_WIDGET(g_object_get_data(G_OBJECT(ask), "language"));
            GtkWidget* error = GTK_WIDGET(g_object_get_data(G_OBJECT(ask), "error"));
            std::string wanted = gtk_editable_get_text(GTK_EDITABLE(name));
            if (wanted.empty()) return;
            const auto languages = comic_script::languages();
            const guint pick = gtk_drop_down_get_selected(GTK_DROP_DOWN(language));
            if (pick >= languages.size()) return;
            std::string problem;
            const std::string made = st->manager().create(wanted, languages[pick], problem);
            if (made.empty()) {
                gtk_label_set_text(GTK_LABEL(error), problem.c_str());
                return;
            }
            st->refresh();
            openInDesktop(st->manager().path(made));
            gtk_window_destroy(GTK_WINDOW(ask));
        };
        g_signal_connect(ok, "clicked", G_CALLBACK(make), ask);
        g_signal_connect(name, "activate", G_CALLBACK(make), ask);
        gtk_window_present(GTK_WINDOW(ask));
    }), state);
    g_signal_connect_swapped(close, "clicked", G_CALLBACK(gtk_window_destroy), dialog);

    state->refresh();
    state->timer = g_timeout_add_seconds(1, +[](gpointer s) -> gboolean {
        static_cast<State*>(s)->refresh();
        return G_SOURCE_CONTINUE;
    }, state);
    g_signal_connect(dialog, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer s) {
        auto* st = static_cast<State*>(s);
        if (st->timer) g_source_remove(st->timer);
        delete st;
    }), state);
    gtk_window_present(GTK_WINDOW(dialog));
}

// ---------------------------------------------------------------- connect
void ChatWindow::connectTo(const SavedServer& target, const std::string& nick, std::string password, bool again) {
    // Ending the old connection on purpose: it is not made again.
    userClosed = true;
    if (session) { session->quit(); lost("Disconnected"); }
    userClosed = false;
    cancelReconnect();
    if (!again) {
        reconnectAttempt = 0;
        reconnectRooms.clear();
    }
    reconnectNick = nick;
    peerAddress.clear();
    ++connectionId;
    server = target;
    IrcSession::Options options{target.host, nick, target.channel, target.tls, target.tls && target.insecure,
                                target.tls ? trustRoots() : std::vector<std::string>{}};
    options.flood = &flood;
    options.scripts = scripts.get();
    options.watch = watchedPeople();
    options.multipleRooms = true;  // a tab for each room you join
    options.protectedRooms = true;  // Room > Protected Room
    options.account = target.mechanism == "EXTERNAL" ? std::string() : target.account;
    options.realName = configString("connect", "realName", "");
    options.ident = configString("connect", "ident", "");
    options.password = std::move(password);
    std::fill(password.begin(), password.end(), '\0');
    options.mechanism = target.mechanism;
    options.pinned = target.tls ? parseFingerprint(target.pin) : std::string();
    if (target.tls && !target.certificate.empty()) {
        // Read now, each time: the key is never kept between connections.
        gchar* pem = nullptr;
        gsize size = 0;
        GError* error = nullptr;
        GStatBuf info{};
        if (g_stat(target.certificate.c_str(), &info) != 0 || info.st_size > 256 * 1024 ||
            !g_file_get_contents(target.certificate.c_str(), &pem, &size, &error) || size == 0) {
            appendStatus("Could not read the client certificate file " + target.certificate +
                         (error ? std::string(": ") + error->message : std::string()));
            g_clear_error(&error);
            if (pem) { std::memset(pem, 0, size); g_free(pem); }
            std::fill(options.password.begin(), options.password.end(), '\0');
            return;
        }
        options.identityPem.assign(pem, size);
        std::memset(pem, 0, size);
        g_free(pem);
    }
    if (again) options.rooms = reconnectRooms;
    watchOnline.clear();
    awayNow = false;
    if (GAction* away = g_action_map_lookup_action(G_ACTION_MAP(window), "away"))
        g_simple_action_set_state(G_SIMPLE_ACTION(away), g_variant_new_boolean(false));
    scriptHost.connectTo(nullptr, {});
    session = std::make_unique<IrcSession>(options, sessionEvents());
    scriptHost.connectTo(session.get(), target.host);
    updateTitle();
    appendStatus("Connecting to " + target.host + ":" + std::to_string(target.port) + (target.tls ? " (TLS)" : " (not encrypted)") + "…");
    cancel = g_cancellable_new();
    client = g_socket_client_new();
    g_socket_client_set_timeout(client, 30);
    g_socket_client_connect_to_host_async(client, target.host.c_str(), guint16(target.port), cancel,
        +[](GObject* source, GAsyncResult* result, gpointer self) {
            GError* error = nullptr;
            GSocketConnection* made = g_socket_client_connect_to_host_finish(G_SOCKET_CLIENT(source), result, &error);
            if (!made && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(error); return; }
            auto* w = static_cast<ChatWindow*>(self);
            if (!made) {
                w->appendStatus(std::string("Could not connect: ") + (error ? error->message : "unknown error"));
                g_clear_error(&error);
                w->closeConnection();
                if (w->reconnectAttempt > 0) w->scheduleReconnect(w->reconnectRooms);
                return;
            }
            w->connection = made;
            w->tune(made);
            GSocketAddress* peer = g_socket_connection_get_remote_address(made, nullptr);
            if (peer) {
                const bool six = g_socket_address_get_family(peer) == G_SOCKET_FAMILY_IPV6;
                w->appendStatus(std::string("Connected over ") + (six ? "IPv6" : "IPv4"));
                // Room calls compare the server's media address with this one.
                if (G_IS_INET_SOCKET_ADDRESS(peer)) {
                    gchar* text = g_inet_address_to_string(g_inet_socket_address_get_address(G_INET_SOCKET_ADDRESS(peer)));
                    w->peerAddress = text ? text : "";
                    g_free(text);
                }
                g_object_unref(peer);
            }
            w->read();
            if (w->session) w->session->connected();
        }, this);
}

void ChatWindow::showConnectDialog(std::optional<SavedServer> preset) {
    GtkWidget* dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), "Chat Connection");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(window));
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(dialog), 480, -1);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    for (auto margin : {&gtk_widget_set_margin_top, &gtk_widget_set_margin_bottom, &gtk_widget_set_margin_start, &gtk_widget_set_margin_end})
        margin(box, 14);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    GtkWidget* heading = gtk_label_new("Connect to a chat server");
    gtk_widget_add_css_class(heading, "title-2");
    gtk_label_set_xalign(GTK_LABEL(heading), 0);
    gtk_box_append(GTK_BOX(box), heading);
    GtkWidget* intro = gtk_label_new("Pick a server or type an address. Each server opens with its own status tab; "
                                     "use File › New Connection to be on another at the same time.");
    gtk_label_set_wrap(GTK_LABEL(intro), TRUE);
    gtk_label_set_xalign(GTK_LABEL(intro), 0);
    gtk_box_append(GTK_BOX(box), intro);

    GtkWidget* listLabel = gtk_label_new_with_mnemonic("_Servers");
    gtk_label_set_xalign(GTK_LABEL(listLabel), 0);
    gtk_box_append(GTK_BOX(box), listLabel);
    GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* list = gtk_list_box_new();
    gtk_label_set_mnemonic_widget(GTK_LABEL(listLabel), list);
    GtkWidget* listScroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(listScroll), list);
    gtk_widget_set_size_request(listScroll, -1, 130);
    gtk_widget_set_hexpand(listScroll, TRUE);
    gtk_widget_add_css_class(listScroll, "frame");
    gtk_box_append(GTK_BOX(row), listScroll);
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget* add = gtk_button_new_with_mnemonic("_Add");
    GtkWidget* remove = gtk_button_new_with_mnemonic("_Remove");
    gtk_box_append(GTK_BOX(buttons), add);
    gtk_box_append(GTK_BOX(buttons), remove);
    gtk_box_append(GTK_BOX(row), buttons);
    gtk_box_append(GTK_BOX(box), row);

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    auto field = [&](int line, const char* text, GtkWidget* widget) {
        GtkWidget* label = gtk_label_new_with_mnemonic(text);
        gtk_label_set_xalign(GTK_LABEL(label), 1);
        gtk_label_set_mnemonic_widget(GTK_LABEL(label), widget);
        gtk_widget_set_hexpand(widget, TRUE);
        gtk_grid_attach(GTK_GRID(grid), label, 0, line, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), widget, 1, line, 1, 1);
    };
    GtkWidget* host = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(host), "Server address, such as eshmaki.me");
    GtkWidget* port = gtk_spin_button_new_with_range(1, 65535, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(port), 6697);
    GtkWidget* nick = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(nick), configString("connect", "nick", "ComicGuest").c_str());
    GtkWidget* realName = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(realName), configString("connect", "realName", "").c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(realName), COMIC_CHAT_PRODUCT);
    GtkWidget* ident = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(ident), configString("connect", "ident", "").c_str());
    gtk_entry_set_placeholder_text(GTK_ENTRY(ident), "Leave empty to use your nickname");
    GtkWidget* room = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(room), "Leave empty to just connect");
    field(0, "Ser_ver", host);
    field(1, "_Port", port);
    field(2, "_Nickname", nick);
    field(3, "Full _name", realName);
    field(4, "_Ident", ident);
    field(5, "_Go to room", room);
    GtkWidget* tls = gtk_check_button_new_with_mnemonic("Use _TLS encryption (post-quantum when the server offers it)");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(tls), TRUE);
    gtk_grid_attach(GTK_GRID(grid), tls, 1, 6, 1, 1);
    GtkWidget* insecure = gtk_check_button_new_with_mnemonic("Accept an _invalid server certificate (not verified)");
    gtk_grid_attach(GTK_GRID(grid), insecure, 1, 7, 1, 1);
    // Account sign-in: the account is saved with the server, the password never.
    GtkWidget* account = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(account), "Leave empty to connect without an account");
    GtkWidget* password = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(password), TRUE);
    field(8, "_Account", account);
    field(9, "Pass_word", password);
    gtk_box_append(GTK_BOX(box), grid);

    // Advanced security: a client certificate, signing in with it, and a
    // server certificate trusted by its fingerprint.
    GtkWidget* advanced = gtk_expander_new_with_mnemonic("Advanced _security");
    GtkWidget* more = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(more), 6);
    gtk_grid_set_column_spacing(GTK_GRID(more), 10);
    gtk_widget_set_margin_top(more, 6);
    auto moreField = [&](int line, const char* text, GtkWidget* widget) {
        GtkWidget* label = gtk_label_new_with_mnemonic(text);
        gtk_label_set_xalign(GTK_LABEL(label), 1);
        gtk_label_set_mnemonic_widget(GTK_LABEL(label), widget);
        gtk_widget_set_hexpand(widget, TRUE);
        gtk_grid_attach(GTK_GRID(more), label, 0, line, 1, 1);
        gtk_grid_attach(GTK_GRID(more), widget, 1, line, 1, 1);
    };
    const char* methods[] = {"Account password (SCRAM or PLAIN)", "Client certificate (SASL EXTERNAL)", nullptr};
    GtkWidget* method = gtk_drop_down_new_from_strings(methods);
    moreField(0, "Sign _in with", method);
    GtkWidget* certRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget* certificate = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(certificate), "None");
    gtk_widget_set_tooltip_text(certificate, "PEM file with your certificate and its unencrypted private key "
                                             "(Ed25519, ECDSA P-256 or RSA). Sent only when the server asks for it.");
    gtk_widget_set_hexpand(certificate, TRUE);
    GtkWidget* browse = gtk_button_new_with_mnemonic("C_hoose…");
    gtk_box_append(GTK_BOX(certRow), certificate);
    gtk_box_append(GTK_BOX(certRow), browse);
    moreField(1, "Client _certificate", certRow);
    GtkWidget* pin = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(pin), "SHA-256 fingerprint (optional)");
    gtk_widget_set_tooltip_text(pin, "For a server that uses its own certificate instead of one from a public "
                                     "certificate authority: 64 hex digits, as the server operator gives them.");
    moreField(2, "Trusted server c_ertificate", pin);
    gtk_expander_set_child(GTK_EXPANDER(advanced), more);
    gtk_box_append(GTK_BOX(box), advanced);
    GtkWidget* problem = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(problem), TRUE);
    gtk_label_set_xalign(GTK_LABEL(problem), 0);
    gtk_widget_add_css_class(problem, "error");
    gtk_widget_set_visible(problem, FALSE);
    gtk_box_append(GTK_BOX(box), problem);

    GtkWidget* actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(actions, GTK_ALIGN_END);
    GtkWidget* cancelButton = gtk_button_new_with_mnemonic("_Cancel");
    GtkWidget* connectButton = gtk_button_new_with_mnemonic("C_onnect");
    gtk_widget_add_css_class(connectButton, "suggested-action");
    gtk_box_append(GTK_BOX(actions), cancelButton);
    gtk_box_append(GTK_BOX(actions), connectButton);
    gtk_box_append(GTK_BOX(box), actions);
    gtk_window_set_default_widget(GTK_WINDOW(dialog), connectButton);
    gtk_entry_set_activates_default(GTK_ENTRY(host), TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(nick), TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(realName), TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(ident), TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(room), TRUE);

    struct Form {
        ChatWindow* owner;
        GtkWidget *dialog, *list, *host, *port, *nick, *realName, *ident, *room, *tls, *insecure, *account, *password;
        GtkWidget *advanced, *method, *certificate, *pin, *problem;
        std::vector<SavedServer> servers;
        void complain(const std::string& text, GtkWidget* focus) {
            gtk_label_set_text(GTK_LABEL(problem), text.c_str());
            gtk_widget_set_visible(problem, TRUE);
            if (focus) gtk_widget_grab_focus(focus);
        }
        void fill() {
            while (GtkWidget* child = gtk_widget_get_first_child(list)) gtk_list_box_remove(GTK_LIST_BOX(list), child);
            for (const auto& s : servers) {
                GtkWidget* label = gtk_label_new(serverLabel(s).c_str());
                gtk_label_set_xalign(GTK_LABEL(label), 0);
                gtk_widget_set_margin_start(label, 6);
                gtk_widget_set_margin_top(label, 3);
                gtk_widget_set_margin_bottom(label, 3);
                gtk_list_box_append(GTK_LIST_BOX(list), label);
            }
        }
        void use(const SavedServer& s) {
            gtk_editable_set_text(GTK_EDITABLE(host), s.host.c_str());
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(port), s.port);
            gtk_check_button_set_active(GTK_CHECK_BUTTON(tls), s.tls);
            gtk_check_button_set_active(GTK_CHECK_BUTTON(insecure), s.tls && s.insecure);
            gtk_editable_set_text(GTK_EDITABLE(room), s.channel.c_str());
            gtk_editable_set_text(GTK_EDITABLE(account), s.account.c_str());
            gtk_drop_down_set_selected(GTK_DROP_DOWN(method), s.mechanism == "EXTERNAL" ? 1 : 0);
            gtk_editable_set_text(GTK_EDITABLE(certificate), s.certificate.c_str());
            gtk_editable_set_text(GTK_EDITABLE(pin), s.pin.c_str());
            if (!s.certificate.empty() || !s.pin.empty() || !s.mechanism.empty())
                gtk_expander_set_expanded(GTK_EXPANDER(advanced), TRUE);
        }
        SavedServer current() const {
            SavedServer s;
            s.host = gtk_editable_get_text(GTK_EDITABLE(host));
            s.port = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(port));
            s.tls = gtk_check_button_get_active(GTK_CHECK_BUTTON(tls));
            s.insecure = s.tls && gtk_check_button_get_active(GTK_CHECK_BUTTON(insecure));
            s.channel = gtk_editable_get_text(GTK_EDITABLE(room));
            s.account = gtk_editable_get_text(GTK_EDITABLE(account));
            s.mechanism = gtk_drop_down_get_selected(GTK_DROP_DOWN(method)) == 1 ? "EXTERNAL" : "";
            s.certificate = gtk_editable_get_text(GTK_EDITABLE(certificate));
            s.pin = gtk_editable_get_text(GTK_EDITABLE(pin));
            for (const auto& saved : servers)
                if (saved.host == s.host) s.network = saved.network;
            return s;
        }
    };
    auto* form = new Form{this, dialog, list, host, port, nick, realName, ident, room, tls, insecure, account, password,
                          advanced, method, certificate, pin, problem, loadServers()};
    g_signal_connect(browse, "clicked", G_CALLBACK(+[](GtkButton*, gpointer f) {
        auto* form = static_cast<Form*>(f);
        GtkFileDialog* chooser = gtk_file_dialog_new();
        gtk_file_dialog_set_title(chooser, "Client Certificate");
        gtk_file_dialog_open(chooser, GTK_WINDOW(form->dialog), nullptr, +[](GObject* source, GAsyncResult* result, gpointer entry) {
            GFile* file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, nullptr);
            if (file) {
                if (char* path = g_file_get_path(file)) { gtk_editable_set_text(GTK_EDITABLE(entry), path); g_free(path); }
                g_object_unref(file);
            }
            g_object_unref(entry);
        }, g_object_ref(form->certificate));
        g_object_unref(chooser);
    }), form);
    g_object_set_data_full(G_OBJECT(dialog), "form", form, +[](gpointer f) { delete static_cast<Form*>(f); });
    form->fill();
    g_signal_connect(list, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer f) {
        auto* form = static_cast<Form*>(f);
        if (!row) return;
        const int index = gtk_list_box_row_get_index(row);
        if (index >= 0 && index < int(form->servers.size())) form->use(form->servers[size_t(index)]);
    }), form);
    auto accept = +[](GtkWidget*, gpointer f) {
        auto* form = static_cast<Form*>(f);
        const SavedServer chosen = form->current();
        const std::string who = gtk_editable_get_text(GTK_EDITABLE(form->nick));
        if (chosen.host.empty() || who.empty()) { gtk_widget_grab_focus(chosen.host.empty() ? form->host : form->nick); return; }
        if (chosen.tls && !chosen.pin.empty() && parseFingerprint(chosen.pin).empty()) {
            form->complain("The trusted server certificate must be a SHA-256 fingerprint: 64 hex digits.", form->pin);
            return;
        }
        if (chosen.mechanism == "EXTERNAL" && (!chosen.tls || chosen.certificate.empty())) {
            form->complain("Signing in with a client certificate needs TLS and a certificate file.", form->certificate);
            return;
        }
        if (!chosen.account.empty() && chosen.mechanism.empty() && (!chosen.tls || (chosen.insecure && chosen.pin.empty()))) {
            form->complain("A password goes only to a server whose certificate was verified: turn on TLS and turn off "
                           "accepting an invalid certificate, or trust its certificate by fingerprint.", form->insecure);
            return;
        }
        std::string secret = gtk_editable_get_text(GTK_EDITABLE(form->password));
        if (!chosen.account.empty() && chosen.mechanism.empty() && secret.empty()) {
            form->complain("Enter the account's password.", form->password);
            return;
        }
        gtk_editable_set_text(GTK_EDITABLE(form->password), "");
        setConfigString("connect", "nick", who);
        setConfigString("connect", "realName", gtk_editable_get_text(GTK_EDITABLE(form->realName)));
        setConfigString("connect", "ident", gtk_editable_get_text(GTK_EDITABLE(form->ident)));
        ChatWindow* owner = form->owner;
        gtk_window_destroy(GTK_WINDOW(form->dialog));
        owner->connectTo(chosen, who, std::move(secret));
    };
    g_signal_connect(list, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow*, gpointer f) {
        auto* form = static_cast<Form*>(f);
        gtk_widget_activate(gtk_window_get_default_widget(GTK_WINDOW(form->dialog)));
    }), form);
    g_signal_connect(connectButton, "clicked", G_CALLBACK(accept), form);
    g_signal_connect_swapped(cancelButton, "clicked", G_CALLBACK(gtk_window_destroy), dialog);
    g_signal_connect(add, "clicked", G_CALLBACK(+[](GtkButton*, gpointer f) {
        auto* form = static_cast<Form*>(f);
        SavedServer s = form->current();
        if (s.host.empty()) { gtk_widget_grab_focus(form->host); return; }
        s.network = s.host;
        form->servers.insert(form->servers.begin(), s);
        saveServers(form->servers);
        form->fill();
        gtk_list_box_select_row(GTK_LIST_BOX(form->list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(form->list), 0));
    }), form);
    g_signal_connect(remove, "clicked", G_CALLBACK(+[](GtkButton*, gpointer f) {
        auto* form = static_cast<Form*>(f);
        GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(form->list));
        if (!row) return;
        const int index = gtk_list_box_row_get_index(row);
        if (index < 0 || index >= int(form->servers.size())) return;
        form->servers.erase(form->servers.begin() + index);
        saveServers(form->servers);
        form->fill();
    }), form);
    g_signal_connect(tls, "toggled", G_CALLBACK(+[](GtkCheckButton* button, gpointer f) {
        auto* form = static_cast<Form*>(f);
        const bool on = gtk_check_button_get_active(button);
        gtk_widget_set_sensitive(form->insecure, on);
        const int current = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(form->port));
        if (on && current == 6667) gtk_spin_button_set_value(GTK_SPIN_BUTTON(form->port), 6697);
        if (!on && current == 6697) gtk_spin_button_set_value(GTK_SPIN_BUTTON(form->port), 6667);
    }), form);
    if (preset) form->use(*preset);
    else if (!form->servers.empty())
        gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0));
    gtk_window_present(GTK_WINDOW(dialog));
}

// ---------------------------------------------------------------- about
// Help > About: the app and its version above, and below a separator the
// butterfly beside the release's dedication to the former MSN staff.
void showAbout(GtkWindow* parent) {
    ComicEngine art(g_argv0);
    GtkWidget* dialog = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dialog), "About " COMIC_CHAT_PRODUCT);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(dialog), parent);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(dialog), FALSE);

    auto picture = [](const Image& image, int size) {
        GtkWidget* p = gtk_image_new();
        if (GdkTexture* texture = textureOf(image)) {
            gtk_image_set_from_paintable(GTK_IMAGE(p), GDK_PAINTABLE(texture));
            g_object_unref(texture);
        }
        gtk_image_set_pixel_size(GTK_IMAGE(p), size);
        return p;
    };
    auto label = [](const char* markup, bool wrap) {
        GtkWidget* l = gtk_label_new(nullptr);
        gtk_label_set_markup(GTK_LABEL(l), markup);
        gtk_label_set_xalign(GTK_LABEL(l), 0);
        if (wrap) {
            gtk_label_set_wrap(GTK_LABEL(l), TRUE);
            gtk_label_set_max_width_chars(GTK_LABEL(l), 46);
        }
        return l;
    };

    GtkWidget* heading = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(heading), label("<span size='x-large' weight='bold'>" COMIC_CHAT_PRODUCT "</span>", false));
    gtk_box_append(GTK_BOX(heading), label("Version " COMIC_CHAT_VERSION, false));
    GtkWidget* blurb = label("The comic-strip chat client, with the original comic art, remastered, for IRC and Onyx servers.", true);
    gtk_widget_set_margin_top(blurb, 6);
    gtk_box_append(GTK_BOX(heading), blurb);
    GtkWidget* small = label("<small>Free software under the MIT license. TLS 1.3 with post-quantum key exchange "
                             "when the server offers it.</small>", true);
    gtk_widget_add_css_class(small, "dim-label");
    gtk_box_append(GTK_BOX(heading), small);
    GtkWidget* top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    GtkWidget* icon = picture(art.appIcon(144), 72);
    gtk_widget_set_valign(icon, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(top), icon);
    gtk_box_append(GTK_BOX(top), heading);

    GtkWidget* bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_append(GTK_BOX(bottom), picture(art.icon("butterfly", 72, 2), 72));
    GtkWidget* dedication = label("<i>" COMIC_CHAT_DEDICATION "</i>", true);
    gtk_widget_set_valign(dedication, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(dedication, TRUE);
    gtk_box_append(GTK_BOX(bottom), dedication);

    GtkWidget* ok = gtk_button_new_with_label("OK");
    gtk_widget_set_halign(ok, GTK_ALIGN_END);
    gtk_widget_add_css_class(ok, "suggested-action");
    g_signal_connect_swapped(ok, "clicked", G_CALLBACK(gtk_window_destroy), dialog);

    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_start(box, 22);
    gtk_widget_set_margin_end(box, 22);
    gtk_widget_set_margin_top(box, 22);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_box_append(GTK_BOX(box), top);
    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(box), bottom);
    gtk_box_append(GTK_BOX(box), ok);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    gtk_window_set_default_widget(GTK_WINDOW(dialog), ok);
    gtk_window_present(GTK_WINDOW(dialog));
}

// ---------------------------------------------------------------- self test
void savePng(GtkWidget* widget, const std::string& path) {
    const int w = gtk_widget_get_width(widget), h = gtk_widget_get_height(widget);
    if (w <= 0 || h <= 0) return;
    GdkPaintable* paintable = gtk_widget_paintable_new(widget);
    GtkSnapshot* snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, w, h);
    GskRenderNode* node = gtk_snapshot_free_to_node(snapshot);
    if (node) {
        GskRenderer* renderer = gtk_native_get_renderer(gtk_widget_get_native(widget));
        GdkTexture* texture = gsk_renderer_render_texture(renderer, node, nullptr);
        gdk_texture_save_to_png(texture, path.c_str());
        g_object_unref(texture);
        gsk_render_node_unref(node);
    }
    g_object_unref(paintable);
}

void ChatWindow::selfTestShots() {
    // Called after the window has connected to the fixture and filled in.
    struct Step { ChatWindow* w; int n; };
    auto* step = new Step{this, 0};
    g_timeout_add(1500, +[](gpointer p) -> gboolean {
        auto* s = static_cast<Step*>(p);
        ChatWindow* w = s->w;
        const std::string dir = g_selfTest.dir + "/";
        switch (s->n++) {
        case 0: savePng(w->window, dir + "gtk-room.png"); w->setBubbles(1); return G_SOURCE_CONTINUE;
        case 1: savePng(w->window, dir + "gtk-rounded.png"); w->setBubbles(0); w->setPanelColumns(3); return G_SOURCE_CONTINUE;
        case 2: savePng(w->window, dir + "gtk-three-per-row.png"); w->setPanelColumns(0); w->setTextMode(true); return G_SOURCE_CONTINUE;
        case 3: savePng(w->window, dir + "gtk-text.png"); w->setTextMode(false); w->setBubbles(0);
                setConfigString("view", "theme", "dark"); w->applyTextTheme(); return G_SOURCE_CONTINUE;
        case 4: savePng(w->window, dir + "gtk-dark.png"); setConfigString("view", "theme", "light"); w->applyTextTheme();
                gtk_notebook_set_current_page(GTK_NOTEBOOK(w->tabs), 0); return G_SOURCE_CONTINUE;
        case 5: savePng(w->window, dir + "gtk-status.png"); w->showConnectDialog(); return G_SOURCE_CONTINUE;
        case 6:
        case 7: {
            // The Connect dialog, then the About box, each in its own window.
            const bool about = s->n == 8;
            for (GList* l = gtk_window_list_toplevels(); l; l = g_list_delete_link(l, l))
                if (l->data != w->window && gtk_widget_get_visible(GTK_WIDGET(l->data))) {
                    savePng(GTK_WIDGET(l->data), dir + (about ? "gtk-about.png" : "gtk-connect.png"));
                    gtk_window_destroy(GTK_WINDOW(l->data));
                }
            if (!about) showAbout(GTK_WINDOW(w->window));
            return G_SOURCE_CONTINUE;
        }
        // Rooms in tabs: join a second room, switch between them, close one.
        case 8:
            selfCheck(w->rooms.size() == 1 && w->current().name == "#root", "one room, #root, before joining another");
            w->joinRoom("#second");
            return G_SOURCE_CONTINUE;
        case 9:
            selfCheck(w->rooms.size() == 2, "joining #second opens a second room");
            selfCheck(gtk_notebook_get_n_pages(GTK_NOTEBOOK(w->tabs)) == 3, "a status tab and a tab for each room");
            selfCheck(w->current().name == "#second" && w->session && w->session->channel() == "#second",
                      "the room just joined is in front and in focus");
            savePng(w->window, dir + "gtk-rooms.png");
            gtk_notebook_set_current_page(GTK_NOTEBOOK(w->tabs),
                gtk_notebook_page_num(GTK_NOTEBOOK(w->tabs), w->rooms[0]->box));
            return G_SOURCE_CONTINUE;
        case 10:
            selfCheck(w->current().name == "#root" && w->session && w->session->channel() == "#root",
                      "choosing the #root tab brings it to the front and into focus");
            // The tab's close button leaves the room.
            gtk_widget_activate(w->rooms[1]->close);
            return G_SOURCE_CONTINUE;
        case 11:
            selfCheck(w->rooms.size() == 1 && w->current().name == "#root", "closing #second's tab leaves it");
            selfCheck(gtk_notebook_get_n_pages(GTK_NOTEBOOK(w->tabs)) == 2, "its tab is gone");
            selfCheck(w->session && w->session->rooms().size() == 1, "the session is in one room");
            return G_SOURCE_CONTINUE;
        // Typing notices and private messages, as the server sends them.
        case 12: {
            if (!w->session) { selfCheck(false, "still connected"); return G_SOURCE_CONTINUE; }
            w->session->receive("@+typing=active :Lynnea!lynnea@fixture TAGMSG #root\r\n:Lynnea!lynnea@fixture PRIVMSG " +
                                w->session->nick() + " :Are you coming to the harbour?\r\n");
            selfCheck(std::string(gtk_label_get_text(GTK_LABEL(w->typingLabel))) == "Lynnea is typing…",
                      "a typing notice says who is typing");
            selfCheck(w->queries.size() == 1 && w->queries[0]->nick == "Lynnea" && w->queries[0]->unread,
                      "a private message opens a query tab, unread");
            if (w->openQuery("Lynnea", true)) {
                gtk_editable_set_text(GTK_EDITABLE(w->input), "On my way");
                g_signal_emit_by_name(w->input, "activate");
            }
            return G_SOURCE_CONTINUE;
        }
        case 13: {
            selfCheck(!w->queries.empty() && !w->queries[0]->unread && w->frontQuery() == w->queries[0].get(),
                      "its query tab is in front, read");
            savePng(w->window, dir + "gtk-query.png");
            if (!w->queries.empty()) {
                GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w->queries[0]->view));
                GtkTextIter start, end;
                gtk_text_buffer_get_bounds(buffer, &start, &end);
                char* text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
                const std::string all = text ? text : "";
                g_free(text);
                selfCheck(all.find("Are you coming to the harbour?") != std::string::npos &&
                          all.find("On my way") != std::string::npos, "the query keeps both sides");
                w->closeQuery(w->queries[0]->page);
            }
            selfCheck(w->queries.empty(), "closing the query removes its tab");
            if (w->session) w->session->receive(":Lynnea!lynnea@fixture PRIVMSG #root :Here I am.\r\n");
            selfCheck(std::string(gtk_label_get_text(GTK_LABEL(w->typingLabel))).empty(), "her message ends the typing notice");
            return G_SOURCE_CONTINUE;
        }
        // Format, Save Comic as PDF and View > Member List.
        case 14: {
            gtk_editable_set_text(GTK_EDITABLE(w->input), "loud");
            gtk_editable_select_region(GTK_EDITABLE(w->input), 0, -1);
            w->format("bold");
            selfCheck(std::string(gtk_editable_get_text(GTK_EDITABLE(w->input))) == "\x02loud\x02", "Format > Bold wraps the selection");
            gtk_editable_set_text(GTK_EDITABLE(w->input), "");
            const std::string pdf = dir + "gtk-comic.pdf";
            selfCheck(w->printComic(pdf), "File > Save Comic as PDF writes the comic");
            gchar* bytes = nullptr;
            gsize size = 0;
            selfCheck(g_file_get_contents(pdf.c_str(), &bytes, &size, nullptr) && size > 1000 && std::string(bytes, 5) == "%PDF-",
                      "the saved comic is a PDF");
            g_free(bytes);
            g_action_group_activate_action(G_ACTION_GROUP(w->window), "member-list", nullptr);
            selfCheck(!gtk_widget_get_visible(w->memberPane), "View > Member List hides the member list");
            return G_SOURCE_CONTINUE;
        }
        case 16: {
            // Message actions: a message with a msgid, a reply to it, its
            // author's edit and a reaction, shown in the transcript.
            if (!w->session) { selfCheck(false, "still connected"); return G_SOURCE_CONTINUE; }
            w->session->receive("@msgid=s1 :Lynnea!lynnea@fixture PRIVMSG #root :Shall we sail?\r\n");
            Room& room = w->current();
            selfCheck(room.lines.count("s1") == 1, "a message with a msgid can be acted on");
            w->messageAction("reply\ns1");
            selfCheck(w->replyTo == "s1" && gtk_widget_get_visible(w->composeLabel), "Reply shows what you reply to");
            gtk_editable_set_text(GTK_EDITABLE(w->input), "Yes, at noon");
            w->send(SpeechMode::say);
            selfCheck(w->replyTo.empty() && !gtk_widget_get_visible(w->composeLabel), "sending the reply ends it");
            w->session->receive("@msgid=s2;+draft/reply=s1 :Bolo!bolo@fixture PRIVMSG #root :Count me in\r\n"
                                "@+draft/edit=s1;msgid=s1 :Lynnea!lynnea@fixture PRIVMSG #root :Shall we sail tonight?\r\n"
                                "@+draft/react=\xF0\x9F\x8E\x89;+draft/reply=s1 :Bolo!bolo@fixture TAGMSG #root\r\n");
            const auto& first = room.lines["s1"];
            selfCheck(first.edited && first.text == "Shall we sail tonight?" && first.reactions.size() == 1,
                      "an edit and a reaction change the line");
            selfCheck(room.lines.count("s2") && room.lines["s2"].quote.find("Lynnea") != std::string::npos,
                      "a reply quotes the message it answers");
            GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(room.text));
            GtkTextIter start, end;
            gtk_text_buffer_get_bounds(buffer, &start, &end);
            char* text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
            const std::string all = text ? text : "";
            g_free(text);
            selfCheck(all.find("Shall we sail tonight? (edited)  \xF0\x9F\x8E\x89") != std::string::npos,
                      "the transcript shows the edit and the reaction");
            w->setTextMode(true);
            return G_SOURCE_CONTINUE;
        }
        case 17: {
            savePng(w->window, dir + "gtk-messages.png");
            w->setTextMode(false);
            // A sealed room message is never shown as its ciphertext, and the
            // protected room needs a proven account (the fixture has none).
            if (!w->session) { selfCheck(false, "still connected"); return G_SOURCE_CONTINUE; }
            w->session->receive("@+onyx/e2ee=mls :Bolo!bolo@fixture PRIVMSG #root :ONYXROOM1 c2VjcmV0\r\n");
            Room& room = w->current();
            GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(room.text));
            GtkTextIter start, end;
            gtk_text_buffer_get_bounds(buffer, &start, &end);
            char* text = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
            const std::string all = text ? text : "";
            g_free(text);
            selfCheck(all.find("[Encrypted room message]") != std::string::npos &&
                          all.find("ONYXROOM1") == std::string::npos,
                      "a sealed message is shown as a placeholder, never as text");
            g_action_group_activate_action(G_ACTION_GROUP(w->window), "protected-room", nullptr);
            selfCheck(!w->forms[0].window && !w->secure &&
                          std::string(gtk_label_get_text(GTK_LABEL(w->statusLabel))).find("Protected rooms need") == 0,
                      "Room > Protected Room asks for a proven Onyx account");
            return G_SOURCE_CONTINUE;
        }
        case 15:
            savePng(w->window, dir + "gtk-no-members.png");
            g_action_group_activate_action(G_ACTION_GROUP(w->window), "member-list", nullptr);
            selfCheck(gtk_widget_get_visible(w->memberPane), "and shows it again");
            w->setComicFont("Sans", 14);
            selfCheck(std::abs(w->engine->comicFontPoints() - 14) < 0.01, "View > Comic Font sets the lettering");
            return G_SOURCE_CONTINUE;
        default:
            std::printf("self-test screenshots written to %s\n", g_selfTest.dir.c_str());
            std::fflush(stdout);
            g_application_quit(g_application_get_default());
            delete s;
            return G_SOURCE_REMOVE;
        }
    }, step);
}

// ---------------------------------------------------------------- application
const char* kCss = R"(
.toolbar { padding: 2px 4px; border-bottom: 1px solid alpha(currentColor, 0.15); }
.toolbar button { padding: 3px; min-width: 30px; min-height: 30px; }
.statusbar { padding: 2px 8px; border-top: 1px solid alpha(currentColor, 0.15); font-size: 0.92em; }
)";

void installIcon() {
    // The remastered app icon, written where the icon theme finds it.
    ComicEngine probe(g_argv0);
    const Image icon = probe.appIcon(256);
    const std::string base = std::string(g_get_user_cache_dir()) + "/comic-chat/icons";
    const std::string dir = base + "/hicolor/256x256/apps";
    g_mkdir_with_parents(dir.c_str(), 0700);
    if (GdkTexture* texture = textureOf(icon)) {
        gdk_texture_save_to_png(texture, (dir + "/comic-chat-gtk.png").c_str());
        g_object_unref(texture);
    }
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(gdk_display_get_default()), base.c_str());
    gtk_window_set_default_icon_name("comic-chat-gtk");
}

GMenu* buildMenu() {
    GMenu* bar = g_menu_new();
    auto section = [](GMenu* menu, std::initializer_list<std::pair<const char*, const char*>> items) {
        GMenu* part = g_menu_new();
        for (const auto& [label, action] : items) g_menu_append(part, label, action);
        g_menu_append_section(menu, nullptr, G_MENU_MODEL(part));
        g_object_unref(part);
    };
    auto submenu = [&](const char* label, GMenu* menu) {
        g_menu_append_submenu(bar, label, G_MENU_MODEL(menu));
        g_object_unref(menu);
    };
    GMenu* file = g_menu_new();
    section(file, {{"_New Connection", "app.new-window"}, {"_Connect…", "win.connect"}, {"_Disconnect", "win.disconnect"}});
    section(file, {{"_Save Transcript…", "win.save-transcript"}, {"Save Comic as P_DF…", "win.save-pdf"}, {"_Print Comic…", "win.print"}});
    section(file, {{"E_xit", "app.quit"}});
    submenu("_File", file);
    GMenu* edit = g_menu_new();
    section(edit, {{"Cu_t", "win.edit-cut"}, {"_Copy", "win.edit-copy"}, {"_Paste", "win.edit-paste"}});
    section(edit, {{"Select _All", "win.edit-select-all"}, {"_Find…", "win.find"}});
    submenu("_Edit", edit);
    GMenu* format = g_menu_new();
    section(format, {{"_Bold", "win.format::bold"}, {"_Italic", "win.format::italic"}, {"_Underline", "win.format::underline"}});
    section(format, {{"Text _Color…", "win.text-color"}, {"C_lear Formatting", "win.format::clear"}});
    submenu("F_ormat", format);
    GMenu* view = g_menu_new();
    section(view, {{"_Comic Strip", "win.comic"}, {"_Plain Text", "win.text"}});
    section(view, {{"_Member List", "win.member-list"}, {"_Status Bar", "win.status-bar"}, {"Comic _Font…", "win.comic-font"}});
    GMenu* textThemes = g_menu_new();
    g_menu_append(textThemes, "_Automatic", "app.text-theme::auto");
    for (const auto& t : kTextThemes) g_menu_append(textThemes, t.name, ("app.text-theme::" + std::string(t.id)).c_str());
    GMenu* theme = g_menu_new();
    g_menu_append(theme, "Match _System", "app.theme::system");
    g_menu_append(theme, "_Light", "app.theme::light");
    g_menu_append(theme, "_Dark", "app.theme::dark");
    GMenu* bubbles = g_menu_new();
    g_menu_append(bubbles, "_Classic", "app.bubbles::0");
    g_menu_append(bubbles, "_Rounded", "app.bubbles::1");
    g_menu_append(bubbles, "S_quare", "app.bubbles::2");
    g_menu_append(bubbles, "_Soft", "app.bubbles::3");
    GMenu* names = g_menu_new();
    GMenu* places = g_menu_new();
    g_menu_append(places, "_Above the Head", "app.name-place::0");
    g_menu_append(places, "At the _Feet", "app.name-place::1");
    g_menu_append(places, "Bottom _Strip", "app.name-place::2");
    g_menu_append(places, "_Hidden", "app.name-place::3");
    GMenu* nameExtras = g_menu_new();
    g_menu_append(nameExtras, "Name _Colors", "app.name-colour");
    g_menu_append(nameExtras, "Show _Time", "app.name-time");
    g_menu_append_section(names, nullptr, G_MENU_MODEL(places));
    g_menu_append_section(names, nullptr, G_MENU_MODEL(nameExtras));
    g_object_unref(places);
    g_object_unref(nameExtras);
    GMenu* columns = g_menu_new();
    GMenu* counts = g_menu_new();
    g_menu_append(counts, "_Automatic (fit the window)", "app.panel-columns::0");
    GMenu* fixed = g_menu_new();
    for (int i = 1; i <= 6; ++i) {
        const std::string label = "_" + std::to_string(i) + " per row";
        const std::string action = "app.panel-columns::" + std::to_string(i);
        g_menu_append(fixed, label.c_str(), action.c_str());
    }
    GMenu* sizes = g_menu_new();
    g_menu_append(sizes, "_Small Panels (more per row)", "app.panel-size::0");
    g_menu_append(sizes, "_Classic Panels", "app.panel-size::1");
    g_menu_append(sizes, "_Large Panels (fewer per row)", "app.panel-size::2");
    g_menu_append_section(columns, nullptr, G_MENU_MODEL(counts));
    g_menu_append_section(columns, nullptr, G_MENU_MODEL(fixed));
    g_menu_append_section(columns, nullptr, G_MENU_MODEL(sizes));
    g_object_unref(counts);
    g_object_unref(fixed);
    g_object_unref(sizes);
    GMenu* looks = g_menu_new();
    g_menu_append_submenu(looks, "T_heme", G_MENU_MODEL(theme));
    g_menu_append_submenu(looks, "Chat _Bubbles", G_MENU_MODEL(bubbles));
    g_menu_append_submenu(looks, "Character _Names", G_MENU_MODEL(names));
    g_menu_append_submenu(looks, "_Panels per Row", G_MENU_MODEL(columns));
    g_menu_append(looks, "Character & _Background…", "win.art-picker");
    g_menu_append(looks, "Choose C_haracter…", "win.character");
    g_menu_append(looks, "Choose _Backdrop…", "win.backdrop");
    g_menu_append(looks, "_Install Character or Background…", "win.install-art");
    g_menu_append_submenu(looks, "Te_xt Theme", G_MENU_MODEL(textThemes));
    g_object_unref(textThemes);
    g_menu_append_section(view, nullptr, G_MENU_MODEL(looks));
    g_object_unref(theme);
    g_object_unref(bubbles);
    g_object_unref(names);
    g_object_unref(columns);
    g_object_unref(looks);
    submenu("_View", view);
    GMenu* room = g_menu_new();
    section(room, {{"_Join Room…", "win.join"}, {"Create Roo_m…", "win.create-room"}, {"_Leave Room", "win.leave"}});
    section(room, {{"Room _List…", "win.room-list"}, {"Room _Properties…", "win.room-properties"}});
    section(room, {{"Load _Older Messages", "win.older"}, {"_Mark Read", "win.mark-read"}});
    section(room, {{"Room _Call…", "win.room-call"}});
    section(room, {{"_Protected Room…", "win.protected-room"}, {"_Verify Onyx Devices…", "win.onyx-devices"}});
    section(room, {{"Send _Backdrop to Room", "win.sync-backdrop"}});
    submenu("_Room", room);
    GMenu* member = g_menu_new();
    ChatWindow::appendMemberItems(member, {});
    submenu("_Member", member);
    GMenu* tools = g_menu_new();
    section(tools, {{"Your _Profile…", "win.profile"}});
    section(tools, {{"_Away", "win.away"}, {"_Notifications…", "win.notifications"},
                    {"Let Others See When I Am _Typing", "win.share-typing"}});
    section(tools, {{"_Flood Protection…", "win.flood"}, {"_Scripts…", "win.scripts"}});
    g_scriptCommands = g_menu_new();
    g_menu_append_submenu(tools, "Script _Commands", G_MENU_MODEL(g_scriptCommands));
    submenu("_Tools", tools);
    GMenu* favorites = g_menu_new();
    section(favorites, {{"_Add to Favorites", "win.add-favorite"}, {"_Open Favorites…", "app.favorites"}});
    section(favorites, {{"_Clear Favorites…", "win.clear-favorites"}});
    submenu("F_avorites", favorites);
    GMenu* window = g_menu_new();
    section(window, {{"_Status", "win.status-tab"}, {"_Room", "win.room-tab"}, {"_Query…", "win.query"}});
    submenu("_Window", window);
    GMenu* help = g_menu_new();
    section(help, {{"Comic Chat _Help", "win.help"}, {"_Commands", "win.commands"}, {"_Report a Problem", "win.report-problem"}});
    section(help, {{"_About Comic Chat", "app.about"}});
    submenu("_Help", help);
    return bar;
}

ChatWindow* activeChat(GtkApplication* app) {
    GtkWindow* active = gtk_application_get_active_window(app);
    return active ? static_cast<ChatWindow*>(g_object_get_data(G_OBJECT(active), "chat")) : nullptr;
}

void activate(GtkApplication* app, gpointer) {
    static bool started = false;
    if (!started) {
        started = true;
        GtkCssProvider* css = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
        gtk_css_provider_load_from_string(css, kCss);
#else
        gtk_css_provider_load_from_data(css, kCss, -1);
#endif
        gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                                   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
        applyTheme(configString("view", "theme", "system"));
        installIcon();
        static const GActionEntry entries[] = {
            {"new-window", +[](GSimpleAction*, GVariant*, gpointer app) {
                (new ChatWindow(GTK_APPLICATION(app)))->showConnectDialog();
            }, nullptr, nullptr, nullptr, {}},
            {"quit", +[](GSimpleAction*, GVariant*, gpointer app) {
                for (auto* w : g_windows) w->quitServer();
                g_application_quit(G_APPLICATION(app));
            }, nullptr, nullptr, nullptr, {}},
            {"favorites", +[](GSimpleAction*, GVariant*, gpointer app) {
                auto favorites = loadServers("favorites");
                if (ChatWindow* w = activeChat(GTK_APPLICATION(app)))
                    w->showConnectDialog(favorites.empty() ? std::nullopt : std::optional<SavedServer>(favorites.back()));
            }, nullptr, nullptr, nullptr, {}},
            {"about", +[](GSimpleAction*, GVariant*, gpointer app) {
                showAbout(gtk_application_get_active_window(GTK_APPLICATION(app)));
            }, nullptr, nullptr, nullptr, {}},
            {"text-theme", nullptr, "s", "'auto'", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                setConfigString("view", "text-theme", g_variant_get_string(value, nullptr));
                for (auto* w : g_windows) w->applyTextTheme();
            }, {}},
            {"theme", nullptr, "s", "'system'", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                const std::string theme = g_variant_get_string(value, nullptr);
                setConfigString("view", "theme", theme);
                applyTheme(theme);
                for (auto* w : g_windows) w->applyTextTheme();
            }, {}},
            {"bubbles", nullptr, "s", "'0'", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                const std::string style = g_variant_get_string(value, nullptr);
                setConfigString("view", "bubbles", style);
                for (auto* w : g_windows) w->setBubbles(std::atoi(style.c_str()));
            }, {}},
            {"name-place", nullptr, "s", "'0'", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                setConfigString("view", "name-place", g_variant_get_string(value, nullptr));
                for (auto* w : g_windows) w->namesChanged();
            }, {}},
            {"name-colour", nullptr, nullptr, "true", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                setConfigString("view", "name-colour", g_variant_get_boolean(value) ? "1" : "0");
                for (auto* w : g_windows) w->namesChanged();
            }, {}},
            {"name-time", nullptr, nullptr, "false", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                setConfigString("view", "name-time", g_variant_get_boolean(value) ? "1" : "0");
                for (auto* w : g_windows) w->namesChanged();
            }, {}},
            {"panel-columns", nullptr, "s", "'0'", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                const std::string columns = g_variant_get_string(value, nullptr);
                setConfigString("view", "panel-columns", columns);
                for (auto* w : g_windows) w->setPanelColumns(std::atoi(columns.c_str()));
            }, {}},
            {"panel-size", nullptr, "s", "'1'", +[](GSimpleAction* action, GVariant* value, gpointer) {
                g_simple_action_set_state(action, value);
                const std::string size = g_variant_get_string(value, nullptr);
                setConfigString("view", "panel-size", size);
                for (auto* w : g_windows) w->setPanelSize(std::atoi(size.c_str()));
            }, {}},
        };
        g_action_map_add_action_entries(G_ACTION_MAP(app), entries, G_N_ELEMENTS(entries), app);
        g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "panel-columns")),
                                  g_variant_new_string(configString("view", "panel-columns", "0").c_str()));
        g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "panel-size")),
                                  g_variant_new_string(configString("view", "panel-size", "1").c_str()));
        g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "text-theme")),
                                  g_variant_new_string(configString("view", "text-theme", "auto").c_str()));
        g_action_change_state(g_action_map_lookup_action(G_ACTION_MAP(app), "theme"),
                              g_variant_new_string(configString("view", "theme", "system").c_str()));
        g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "bubbles")),
                                  g_variant_new_string(configString("view", "bubbles", "0").c_str()));
        g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "name-place")),
                                  g_variant_new_string(configString("view", "name-place", "0").c_str()));
        g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "name-colour")),
                                  g_variant_new_boolean(configString("view", "name-colour", "1") == "1"));
        g_simple_action_set_state(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(app), "name-time")),
                                  g_variant_new_boolean(configString("view", "name-time", "0") == "1"));
        GMenu* menu = buildMenu();
        gtk_application_set_menubar(app, G_MENU_MODEL(menu));
        g_object_unref(menu);
        const char* connectKeys[] = {"<Primary>k", nullptr};
        const char* quitKeys[] = {"<Primary>q", nullptr};
        const char* comicKeys[] = {"<Primary><Shift>c", nullptr};
        const char* textKeys[] = {"<Primary><Shift>t", nullptr};
        const char* statusKeys[] = {"<Primary>1", nullptr};
        const char* roomKeys[] = {"<Primary>2", nullptr};
        gtk_application_set_accels_for_action(app, "win.connect", connectKeys);
        gtk_application_set_accels_for_action(app, "app.quit", quitKeys);
        gtk_application_set_accels_for_action(app, "win.comic", comicKeys);
        gtk_application_set_accels_for_action(app, "win.text", textKeys);
        gtk_application_set_accels_for_action(app, "win.status-tab", statusKeys);
        gtk_application_set_accels_for_action(app, "win.room-tab", roomKeys);
        const char* helpKeys[] = {"F1", nullptr};
        const char* listKeys[] = {"<Primary>l", nullptr};
        const char* findKeys[] = {"<Primary>f", nullptr};
        const char* saveKeys[] = {"<Primary>s", nullptr};
        gtk_application_set_accels_for_action(app, "win.help", helpKeys);
        gtk_application_set_accels_for_action(app, "win.room-list", listKeys);
        gtk_application_set_accels_for_action(app, "win.find", findKeys);
        gtk_application_set_accels_for_action(app, "win.save-transcript", saveKeys);
    }
    auto* chat = new ChatWindow(app);
    if (g_selfTest.active) {
        SavedServer fixture{"Fixture", g_selfTest.host, g_selfTest.port, false, "#root", false};
        chat->connectTo(fixture, "Inkwell");
        g_timeout_add_once(6000, +[](gpointer c) { static_cast<ChatWindow*>(c)->selfTestShots(); }, chat);
    } else {
        chat->showConnectDialog();
    }
}

} // namespace

int main(int argc, char** argv) {
    g_argv0 = argv[0];
    // comic-chat-gtk --self-test DIR HOST PORT: connect to a local fixture,
    // save screenshots of each view and quit.
    if (argc == 5 && std::string(argv[1]) == "--self-test") {
        g_selfTest = {argv[2], argv[3], std::atoi(argv[4]), true};
        g_setenv("XDG_CONFIG_HOME", (g_selfTest.dir + "/config").c_str(), TRUE);
        argc = 1;
    }
    GtkApplication* app = gtk_application_new("io.github.comic_chat.gtk", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(activate), nullptr);
    const int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return g_selfTest.failures ? 1 : status;
}
