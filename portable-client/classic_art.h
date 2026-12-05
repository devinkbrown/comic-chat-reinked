#pragma once
#include "classic_pose.h"
#include "../v2.5-beta-1-modern/comic_wire.h"
#include "../v2.5-beta-1-modern/panel_geometry.h"
#include <QCache>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QIcon>
#include <QStringList>
#include <QVector>
#include <map>

class QPainter;
struct ArtPose {
    float emotion{}, intensity{};
    int wireEmotion{};
    int cx{}, cy{}, dx{}, dy{}, faceX{}, faceY{};
    classic_panel::Dimensions size{};
    QString drawing, mask, aura, drawingHD, maskHD, auraHD;
};
struct ArtPack {
    int flags{};
    QString icon, wireName;
    QVector<ArtPose> faces, bodies;
};
struct ArtActor {
    const ArtPack* pack{};
    int face{-1}, body{-1};
    classic_panel::Body dimensions() const;
};

class ClassicArt {
public:
    ClassicArt();
    static QIcon uiIcon(const QString& name);
    QStringList avatars, alternateAvatars, backdrops;
    QStringList titles;
    QString starring;
    QFont comicFont;
    bool ready() const { return !avatars.isEmpty() && !backdrops.isEmpty(); }
    ArtActor select(const QString& avatar, const std::vector<ClassicExpression>& emotions, ArtActor previous = {}) const;
    const ArtPack* avatarPack(const QString& name) const;
    // The head for member lists and the title cast: the remastered face
    // when the character has one, otherwise the original icon.
    void drawIcon(QPainter& painter,const QString& avatar,QRectF bounds);
    // The original registered AVB icon, as the 1996 client drew it.
    void drawOriginalIcon(QPainter& painter,const QString& avatar,QRectF bounds);
    ArtActor directed(const QString& avatar, const classic_wire::Display& display, bool matchingAvatar, ArtActor previous) const;
    void drawActor(QPainter& painter, const ArtActor& actor, classic_panel::Rect target, bool facingLeft = false);
    void drawBackdrop(QPainter& painter, const QString& name, QRect target, classic_panel::Camera camera);
private:
    std::map<QString,ArtPack> packs_;
    QCache<QString,QImage> images_{64 * 1024};
    std::map<QString,QImage> portraits_;
    const QImage* image(const QString& name);
    // The remastered neutral face, cut out on transparency, or null when the
    // character has only original art.
    const QImage* portrait(const QString& avatar, const ArtPack& pack);
};
