// SPDX-License-Identifier: MIT
#include "comic_engine.h"

#include "../comic_canvas.h"

#include <QApplication>
#include <QEventLoop>
#include <QIcon>
#include <QImage>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>

namespace comic_native {

const WheelFace kWheelFaces[8] = {
    {0, "glyphs/shout", "Shout"}, {1, "glyphs/laugh", "Laugh"}, {2, "glyphs/happy", "Happy"},
    {7, "glyphs/coy", "Coy"},     {10, "glyphs/bored", "Bored"}, {3, "glyphs/sad", "Sad"},
    {9, "glyphs/scared", "Scared"}, {8, "glyphs/angry", "Angry"},
};

namespace {
QString q(const std::string& s) { return QString::fromStdString(s); }
std::string s(const QString& q) { return q.toStdString(); }

Image toImage(const QImage& source, double scale) {
    Image out;
    if (source.isNull()) return out;
    const QImage image = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    out.width = image.width();
    out.height = image.height();
    out.scale = scale;
    out.pixels.resize(size_t(out.width) * size_t(out.height));
    for (int y = 0; y < out.height; ++y)
        std::memcpy(out.pixels.data() + size_t(y) * size_t(out.width), image.constScanLine(y), size_t(out.width) * 4);
    return out;
}
QImage blank(int width, int height, double scale) {
    QImage image(QSize(std::max(1, width), std::max(1, height)) * scale, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);
    return image;
}
QApplication* startQt(const char* argv0) {
    if (auto* existing = qobject_cast<QApplication*>(QCoreApplication::instance())) return existing;
    // Off screen: Qt draws into images and never opens a window of its own.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    // Qt runs its own event loop, pumped by the interface; it must not share
    // GLib's default context with GTK.
    qputenv("QT_NO_GLIB", "1");
    static int argc = 1;
    static std::string program = argv0 ? argv0 : "comic-chat";
    static char* argv[] = {program.data(), nullptr};
    auto* app = new QApplication(argc, argv);
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    return app;
}
} // namespace

struct ComicEngine::State {
    QApplication* app = nullptr;
    QWidget viewport;
    ComicCanvas* canvas = nullptr;
    double scale = 1;
    QString announced;
    QSize laidOut;
};

ComicEngine::ComicEngine(const char* argv0) : d(nullptr) {
    QApplication* app = startQt(argv0);
    d.reset(new State);
    d->app = app;
    d->viewport.resize(720, 540);
    d->canvas = new ComicCanvas(&d->viewport);
    d->canvas->resize(720, 540);
    d->canvas->beginChannel();
    pump();
}

ComicEngine::~ComicEngine() = default;

bool ComicEngine::artReady() const { return d->canvas->artwork().ready(); }

void ComicEngine::pump() {
    // The host's run loop may come back here while Qt is running its events.
    static bool pumping = false;
    if (pumping) return;
    pumping = true;
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    pumping = false;
}

void ComicEngine::setViewport(int width, int height, double scale) {
    d->scale = scale > 0 ? scale : 1;
    width = std::max(200, width);
    height = std::max(154, height);
    if (d->viewport.size() != QSize(width, height)) d->viewport.resize(width, height);
    if (d->laidOut != QSize(width, height)) {
        // Hidden widgets get no resize events: lay out explicitly.
        d->laidOut = QSize(width, height);
        d->canvas->resize(width, height);
        d->canvas->relayout();
    }
    pump();
    d->canvas->resize(width, std::max(height, d->canvas->minimumHeight()));
}

int ComicEngine::pageHeight() const { return std::max(d->canvas->minimumHeight(), d->viewport.height()); }

Image ComicEngine::renderPage() {
    pump();
    const QSize size(d->canvas->width(), pageHeight());
    d->canvas->resize(size);
    QImage image = blank(size.width(), size.height(), d->scale);
    d->canvas->render(&image);
    return toImage(image, d->scale);
}

void ComicEngine::setDark(bool dark, std::uint32_t page) {
    QPalette palette = QApplication::style()->standardPalette();
    if (dark) {
        palette.setColor(QPalette::Window, QColor(32, 32, 32));
        palette.setColor(QPalette::Base, QColor(28, 28, 28));
        palette.setColor(QPalette::Text, QColor(235, 235, 235));
        palette.setColor(QPalette::WindowText, QColor(235, 235, 235));
    }
    if (page) {
        palette.setColor(QPalette::Window, QColor::fromRgb(page));
        palette.setColor(QPalette::Base, QColor::fromRgb(page));
    }
    QApplication::setPalette(palette);
    d->canvas->setPalette(palette);
    d->canvas->update();
}

void ComicEngine::setBubbleStyle(int style) { d->canvas->setBubbleStyle(style); }
void ComicEngine::setNames(int place, bool colour, bool time) { d->canvas->setNames(place, colour, time); }
void ComicEngine::setComicFont(const std::string& family, double points) {
    if (family.empty() || !(points >= 6 && points <= 72)) return;
    QFont font(q(family));
    font.setPointSizeF(points);
    d->canvas->setComicFont(font);
    d->laidOut = {};
}
std::string ComicEngine::comicFontFamily() const { return s(d->canvas->font().family()); }
double ComicEngine::comicFontPoints() const { return d->canvas->font().pointSizeF(); }
int ComicEngine::bubbleStyle() const { return d->canvas->bubbleStyle(); }
void ComicEngine::setPanelColumns(int columns) { d->canvas->setPanelColumns(columns); d->laidOut = {}; }
void ComicEngine::setPanelSize(int size) { d->canvas->setPanelSize(size); d->laidOut = {}; }
bool ComicEngine::setBackdrop(const std::string& name) { return d->canvas->setBackdrop(q(name)); }
bool ComicEngine::setRoomBackdrop(const std::string& name) { return d->canvas->setRoomBackdrop(q(name)); }
std::string ComicEngine::backdrop() const { return s(d->canvas->currentBackdrop()); }
std::vector<std::string> ComicEngine::backdrops() const {
    std::vector<std::string> out;
    for (const auto& name : d->canvas->artwork().backdrops) out.push_back(s(name));
    return out;
}

bool ComicEngine::installArt(const std::string& path, std::string& error) {
    QString why;
    const bool ok = !d->canvas->installArt(q(path), &why).isEmpty();
    error = ok ? std::string() : s(why);
    return ok;
}
bool ComicEngine::refreshArt() { return d->canvas->refreshArt(); }
std::string ComicEngine::customArtFolder() { return s(ClassicArt::customArtFolder()); }

void ComicEngine::beginChannel(const std::string& localNick) {
    d->canvas->beginChannel(q(localNick));
    d->announced.clear();
}
void ComicEngine::join(const std::string& nick) { d->canvas->joinUser(q(nick)); }
void ComicEngine::leave(const std::string& nick) { d->canvas->forgetUser(q(nick)); }
void ComicEngine::rename(const std::string& from, const std::string& to) { d->canvas->renameUser(q(from), q(to)); }
void ComicEngine::addMessage(const std::string& nick, const std::string& wire, const std::string& id) {
    d->canvas->addWireMessage(q(nick), wire, {}, q(id));
}
void ComicEngine::addAction(const std::string& nick, const std::string& text, const std::string& id) {
    d->canvas->addWireMessage(q(nick), "\001ACTION " + text + "\001", {}, q(id));
}
bool ComicEngine::editMessage(const std::string& id, const std::string& nick, const std::string& wire) {
    return d->canvas->editMessage(q(id), q(nick), wire);
}
void ComicEngine::removeMessage(const std::string& id) { d->canvas->redactMessage(q(id)); }

std::vector<std::string> ComicEngine::members() const {
    std::vector<std::string> out;
    for (const auto& name : d->canvas->members()) out.push_back(s(name));
    return out;
}
std::vector<std::string> ComicEngine::avatars() const {
    std::vector<std::string> out;
    for (const auto& name : d->canvas->artwork().avatars) out.push_back(s(name));
    return out;
}
std::string ComicEngine::localAvatar() const { return s(d->canvas->localAvatarName()); }
void ComicEngine::selectLocalAvatar(const std::string& avatar) { d->canvas->selectLocalAvatar(q(avatar)); }

Image ComicEngine::memberIcon(const std::string& nick, int size, double scale) {
    QImage image = blank(size, size, scale);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    d->canvas->drawMemberIcon(painter, q(nick), QRectF(0, 0, size, size));
    painter.end();
    return toImage(image, scale);
}

Image ComicEngine::character(const std::string& avatar, int emotion, int width, int height, double scale,
                             std::uint32_t background) {
    QImage image = blank(width, height, scale);
    image.fill(QColor::fromRgba(background));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    d->canvas->drawCharacter(painter, QRect(0, 0, width, height), q(avatar.empty() ? localAvatar() : avatar), emotion);
    painter.end();
    return toImage(image, scale);
}

Image ComicEngine::scenePreview(const std::string& avatar, const std::string& backdropName, int emotion,
                                int width, int height, double scale) {
    QImage image = blank(width, height, scale);
    image.fill(QColor(0xf4, 0xee, 0xdd));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    d->canvas->drawScenePreview(painter, QRect(0, 0, width, height),
                                q(avatar.empty() ? localAvatar() : avatar),
                                q(backdropName.empty() ? backdrop() : backdropName), emotion);
    painter.end();
    return toImage(image, scale);
}

Image ComicEngine::icon(const std::string& name, int size, double scale) {
    const QIcon icon = ClassicArt::uiIcon(q(name));
    if (icon.isNull()) return {};
    QImage image = blank(size, size, scale);
    QPainter painter(&image);
    icon.paint(&painter, QRect(0, 0, size, size));
    painter.end();
    return toImage(image, scale);
}

Image ComicEngine::appIcon(int size) {
    // The remastered application icon from the art bundle.
    const QIcon icon = ClassicArt::uiIcon(QStringLiteral("comic-chat-app"));
    if (icon.isNull()) return {};
    const QImage art = icon.pixmap(size, size).toImage();
    return toImage(art.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation), 1);
}

std::string ComicEngine::characterName() const {
    const auto* pack = d->canvas->artwork().avatarPack(d->canvas->localAvatarName());
    return pack ? s(pack->wireName) : std::string();
}

void ComicEngine::prependHistory(const std::vector<ircv3::HistoryEntry>& entries) {
    if (!entries.empty()) d->canvas->prependHistory(entries);
}

std::string ComicEngine::announcement() {
    const auto* pack = d->canvas->artwork().avatarPack(d->canvas->localAvatarName());
    if (!pack || pack->wireName.isEmpty()) return {};
    d->announced = pack->wireName;
    return "# Appears as " + s(pack->wireName);
}

std::string ComicEngine::annotate(int emotion, int mode, std::string& announcement, bool comicView) {
    announcement.clear();
    const auto wireMode = mode == 1 ? classic_wire::Mode::think : mode == 2 ? classic_wire::Mode::whisper : classic_wire::Mode::say;
    if (!comicView && emotion < 0 && wireMode == classic_wire::Mode::say) return {};
    const auto& art = d->canvas->artwork();
    const QString avatar = d->canvas->localAvatarName();
    const auto* pack = art.avatarPack(avatar);
    if (!pack) return {};
    std::vector<ClassicExpression> wanted;
    if (emotion >= 0) wanted.push_back({static_cast<comic_pose::Emotion>(emotion), 1});
    const auto actor = art.select(avatar, wanted);
    auto wirePose = [](const ArtPose& pose, int index) {
        const int code = pose.wireEmotion == 0 || pose.wireEmotion == 9 ? 1 : pose.wireEmotion;
        return classic_wire::Pose{index, code, int(pose.intensity * 10)};
    };
    classic_wire::Display info;
    info.requested = emotion >= 0;
    info.mode = wireMode;
    if (actor.body < 0 || actor.body >= pack->bodies.size()) return {};
    const bool single = pack->faces.empty();
    info.gesture = single ? classic_wire::Pose{actor.body, 1, 0} : wirePose(pack->bodies[actor.body], actor.body);
    info.expression = single ? wirePose(pack->bodies[actor.body], 0)
                    : actor.face >= 0 && actor.face < pack->faces.size() ? wirePose(pack->faces[actor.face], actor.face)
                                                                         : classic_wire::Pose{0, 1, 0};
    if (pack->wireName != d->announced) {
        announcement = "# Appears as " + s(pack->wireName);
        d->announced = pack->wireName;
    }
    return classic_wire::encode(info, true);
}

std::string ComicEngine::plainText(const std::string& wire) const {
    std::string_view text(wire);
    if (text.starts_with("(#")) {
        const auto end = text.find(") ");
        if (end != text.npos) text.remove_prefix(end + 2);
    }
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == 3) { // colour: up to two digits, optionally ",nn"
            int digits = 0;
            while (i + 1 < text.size() && digits < 2 && std::isdigit(static_cast<unsigned char>(text[i + 1]))) { ++i; ++digits; }
            if (i + 2 < text.size() && text[i + 1] == ',' && std::isdigit(static_cast<unsigned char>(text[i + 2]))) {
                ++i; digits = 0;
                while (i + 1 < text.size() && digits < 2 && std::isdigit(static_cast<unsigned char>(text[i + 1]))) { ++i; ++digits; }
            }
            continue;
        }
        if (c < 0x20) continue;
        out += char(c);
    }
    return out;
}

} // namespace comic_native
