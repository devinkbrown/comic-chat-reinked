// SPDX-License-Identifier: MIT
#pragma once
// The Comic Chat page renderer for the native interfaces. It runs the same
// engine as the Qt client (original pose rules, Woodring balloons, panel
// layout and art) off screen and returns pictures for the interface to show,
// so GTK 4 and AppKit draw the same comic. No Qt types cross this header.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../ircv3.h"

namespace comic_native {

// Premultiplied 32-bit pixels, 0xAARRGGBB in native byte order (Cairo's
// ARGB32 and Core Graphics' premultiplied-first little-endian layout).
struct Image {
    int width = 0, height = 0;
    double scale = 1;
    std::vector<std::uint32_t> pixels;
    bool empty() const { return pixels.empty(); }
};

// Emotion-wheel faces, clockwise from the top, as in the original.
struct WheelFace { int emotion; const char* glyph; const char* name; };
extern const WheelFace kWheelFaces[8];

class ComicEngine {
public:
    // One page per window. The first engine starts Qt off screen; argv0
    // locates the art bundle next to the program.
    explicit ComicEngine(const char* argv0 = nullptr);
    ~ComicEngine();
    ComicEngine(const ComicEngine&) = delete;
    ComicEngine& operator=(const ComicEngine&) = delete;

    bool artReady() const;
    // Runs the engine's queued work; call it from the interface's idle loop.
    void pump();

    // The page. width and height are the visible area in device-independent
    // pixels; scale is the display's pixel ratio.
    void setViewport(int width, int height, double scale);
    int pageHeight() const;
    Image renderPage();

    // page is the 0xRRGGBB colour behind the panels, from the window's theme;
    // 0 keeps the plain light or dark one.
    void setDark(bool dark, std::uint32_t page = 0);
    // The comic's lettering (View > Comic Font): a font family and its size
    // in points. An empty family, or a size outside 6 to 72, changes nothing.
    void setComicFont(const std::string& family, double points);
    std::string comicFontFamily() const;
    double comicFontPoints() const;
    void setBubbleStyle(int style); // 0 classic, 1 rounded, 2 square, 3 soft
    int bubbleStyle() const;
    // place: 0 above the head, 1 at the feet, 2 bottom strip, 3 hidden.
    void setNames(int place, bool colour, bool time);
    // Panels per row: 0 automatic (as many as fit), or 1 to 8.
    void setPanelColumns(int columns);
    // Smallest automatic panel: 0 small, 1 classic, 2 large.
    void setPanelSize(int size);
    // Your own backdrop. False for a backdrop the art does not have.
    bool setBackdrop(const std::string& name);
    // The room's backdrop from an operator, shown until you choose your own
    // or beginChannel() starts another room.
    bool setRoomBackdrop(const std::string& name);
    // The backdrop on the page now.
    std::string backdrop() const;
    std::vector<std::string> backdrops() const;
    // Installs a Comic Chat character (.avb) or backdrop (.bgb) file into the
    // user's art folder and this engine; avatars() and backdrops() list it at
    // once. False with error set when the file is refused.
    bool installArt(const std::string& path, std::string& error);
    // Picks up art another engine installed; true when the lists changed.
    bool refreshArt();
    // Where installed art is kept.
    static std::string customArtFolder();

    void beginChannel(const std::string& localNick);
    void join(const std::string& nick);
    void leave(const std::string& nick);
    void rename(const std::string& from, const std::string& to);
    // A line as it arrived, pose annotation included; id is its msgid, if any.
    void addMessage(const std::string& nick, const std::string& wire, const std::string& id = {});
    void addAction(const std::string& nick, const std::string& text, const std::string& id = {});
    // Its author's new words for a message, and an operator's removal of one.
    bool editMessage(const std::string& id, const std::string& nick, const std::string& wire);
    void removeMessage(const std::string& id);

    std::vector<std::string> members() const;
    std::vector<std::string> avatars() const;
    std::string localAvatar() const;
    void selectLocalAvatar(const std::string& avatar);

    Image memberIcon(const std::string& nick, int size, double scale);
    // background is 0xAARRGGBB; the original art's mask operations need an
    // opaque backdrop, so pass the colour the picture will sit on.
    Image character(const std::string& avatar, int emotion, int width, int height, double scale,
                    std::uint32_t background = 0xffffffff);
    // Combined character + background preview panel for pickers.
    Image scenePreview(const std::string& avatar, const std::string& backdropName, int emotion,
                       int width, int height, double scale);
    // Toolbar and wheel glyphs from the remastered art, such as "glyphs/happy".
    Image icon(const std::string& name, int size, double scale);
    // The application icon.
    Image appIcon(int size);

    // The pose annotation for a line said with an emotion (or -1) and mode
    // (0 say, 1 think, 2 whisper). announcement is set when the character
    // must be announced first. In comic view every line carries its pose, as
    // in the original; in text view only thoughts and chosen emotions do.
    std::string annotate(int emotion, int mode, std::string& announcement, bool comicView = false);
    // "# Appears as <character>" for the room, noted as announced; empty
    // without a character.
    std::string announcement();
    // The local character's name on the wire ("bolo"), for private replies.
    std::string characterName() const;
    // Plain text for the transcript: the annotation removed.
    std::string plainText(const std::string& wire) const;
    // Earlier messages of the room (CHATHISTORY), oldest first, placed
    // before the panels already on the page.
    void prependHistory(const std::vector<ircv3::HistoryEntry>& entries);

private:
    struct State;
    std::unique_ptr<State> d;
};

} // namespace comic_native
