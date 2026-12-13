#pragma once
#include "classic_pose.h"
#include "../windows/comic_wire.h"
#include "../windows/panel_geometry.h"
#include <QCache>
#include <QFont>
#include <QHash>
#include <QImage>
#include <QIcon>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <map>

class QPainter;
class QJsonObject;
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
    // Characters (.avb) and backdrops (.bgb) the user installed: the
    // per-user folder ("art" in the application's data location) is read
    // after the bundled art, and a bundled name wins over a file there.
    static QString customArtFolder();
    // Checks an .avb or .bgb, copies it into customArtFolder() (replacing an
    // earlier copy, never a bundled name) and loads it here at once. Returns
    // its name in avatars or backdrops, or an empty string and *error.
    QString installArt(const QString& path, QString* error = nullptr);
    // Loads files added to (or replaced in) customArtFolder() since this art
    // was read, such as another window's installArt. True when any were.
    bool refreshCustomArt();
    struct Prefetch {
        QStringList portraits;
        QSize portraitSize;
        struct Backdrop {
            QString name;
            QRect target;
            classic_panel::Camera camera;
            QSize physicalSize;
        };
        std::vector<Backdrop> backdrops;
        struct Actor {
            ArtActor actor;
            classic_panel::Rect target;
            qreal dpr{1.0};
        };
        std::vector<Actor> actors;
    };
    void prepare(const Prefetch& batch);
    // Bound cache capacities (in KiB), primarily for tests exercising eviction.
    void setCacheLimits(qsizetype imagesKiB, qsizetype masksKiB, qsizetype spritesKiB);
    // Bypass all caches and fast paths (direct reference rendering), for tests.
    void setDirectRender(bool enabled) { directRender_ = enabled; }
    bool directRender() const { return directRender_; }
    struct CacheStats {
        qsizetype imagesKiB{}, masksKiB{}, spritesKiB{};
        qsizetype images{}, masks{}, sprites{};
    };
    CacheStats cacheStats() const;
    ArtActor directed(const QString& avatar, const classic_wire::Display& display, bool matchingAvatar, ArtActor previous) const;
    void drawActor(QPainter& painter, const ArtActor& actor, classic_panel::Rect target, bool facingLeft = false);
    void drawBackdrop(QPainter& painter, const QString& name, QRect target, classic_panel::Camera camera);
private:
    std::map<QString,ArtPack> packs_;
    // Lower-case bundled names and wire names, which custom art cannot take.
    QSet<QString> bundled_;
    // Custom art loaded: file -> its size and time, and name -> file.
    QHash<QString,QString> customStamps_, customFiles_;
    // Packs replaced by a newer install stay alive: actors point into them.
    std::vector<std::map<QString,ArtPack>::node_type> retired_;
    void loadBundled();
    bool buildPack(const QString& key, const QJsonObject& entry, ArtPack& pack) const;
    void addPack(const QString& key, const QString& kind, ArtPack pack);
    QString loadCustomFile(const QString& file, QString* error);
    struct PlaneInfo {
        QSize size;
        bool jpeg{};
    };
    struct PortraitBounds {
        QRectF norm;
        QSize planeSize;
    };
    // Full dimensions and JPEG flag for planes already inspected, so cache
    // lookups compute the JPEG DCT scale without decompressing the resource.
    QHash<QString,PlaneInfo> planeInfo_;
    // Normalized cropped face bounds from mask/aura (or maskless drawing), so
    // portrait JPEG DCT scale is chosen from the cropped face size.
    QHash<QString,PortraitBounds> portraitBounds_;
    // Decoded planes (keyed by plane name and DCT scale), in KiB.
    QCache<QString,QImage> images_{768 * 1024};
    // Pre-softened coverage masks (size-independent stage), in KiB.
    QCache<QString,QImage> masks_{384 * 1024};
    std::map<std::pair<QString,int>,QImage> portraits_;
    // Drawings and white outlines scaled for the screen (enlarged poses).
    QCache<QString,QImage> sprites_{192 * 1024};
    bool directRender_{false};
    QImage directPortrait_;
    QSize portraitDrawNeed(const ArtPose& face, QSize physBounds);
    QImage directCoverage(const QString& plane, int upscale, QSize size);
    QImage softMask(const QString& plane, int upscale);
    QImage outline(const QString& plane, int upscale, QSize size);
    QImage painting(const QString& name, QSize size, const QString& edge = {}, int upscale = 1);
    QImage loadRaw(const QString& name) const;
    // Draws a pose with smooth edges; false when it is shown at original size
    // or has no remastered painting, which keep the 1996 raster operations.
    bool drawSmoothActor(QPainter& painter, const ArtActor& actor, QRect head, QRect body);
    QImage image(const QString& name, QSize needed = {});
    // The remastered neutral face, cut out on transparency, or null when the
    // character has only original art.
    const QImage* portrait(const QString& avatar, const ArtPack& pack, QSize needed = {});
};
