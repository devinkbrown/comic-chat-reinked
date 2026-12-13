#include "../comic_canvas.h"
#include "../jxl_jpeg.h"
#include <algorithm>
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QImageReader>
#include <QPdfWriter>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <QDir>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimeZone>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <thread>
#if defined(Q_OS_MACOS)
#include <malloc/malloc.h>
#elif defined(Q_OS_LINUX) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
#include <malloc.h>
#elif defined(Q_OS_FREEBSD)
#include <malloc_np.h>
#endif

// Captured from BreakIntoLines on an x64 native MFC memory DC with Courier
// New. Using character-cell widths isolates the original word-break policy
// from an installed font's point-to-pixel and hinting differences.
static bool nativeBreaks() {
    const std::array<const char*,16> reference{
        "0,4 5,4 10,6 16,3 20,4",
        "0,9 10,9 20,4",
        "0,9 10,9 20,4",
        "0,9 10,14",
        "0,6 6,6 12,6 19,4 24,3",
        "0,9 9,9 19,8",
        "0,12 12,11 24,3",
        "0,18 19,8",
        "0,5 6,5 12,4 17,6",
        "0,5 6,5 12,4 17,6",
        "0,11 12,11",
        "0,16 17,6",
        "0,3 5,3 9,5 17,4 22,4",
        "0,8 9,5 17,9",
        "0,8 9,12 22,4",
        "0,8 9,17"};
    QFont font;
    for (const auto& face:QStringList{"Courier New","DejaVu Sans Mono","Liberation Mono","Noto Sans Mono"}) {
        if (QFontDatabase::families().contains(face)) {font.setFamily(face);break;}
    }
    if (!QFontDatabase::isFixedPitch(font.family())) {
        for (const auto& face:QFontDatabase::families())
            if (QFontDatabase::isFixedPitch(face)) {font.setFamily(face);break;}
    }
    font.setKerning(false);
    font.setPixelSize(16);
    const auto cell=comic_text::shape("M",{},font)->lineAt(0).naturalTextWidth();
    int fixture=0;
    for (QString sample:{"THIS IS A LONG-WORD HERE","ONE/TWO.THREE FOUR FIVE SIX",
                         "ABCDE FGHIJ KLMN OPQRST","ONE  TWO\nTHREE   FOUR FIVE"}) {
        for (int columns:{6,9,12,18}) {
            QStringList rows;
            int start=0;
            while (start<sample.size()) {
                auto row=comic_text::nextLine(sample,{},font,start,cell*columns+.01);
                rows.append(QString::number(start)+','+QString::number(row.length));
                start=comic_text::following(sample,start+row.length);
            }
            if (rows.join(' ')!=reference[fixture++]) {
                std::fprintf(stderr,"Native line fixture %d: got %s\n",fixture,qPrintable(rows.join(' ')));
                return false;
            }
        }
    }
    return true;
}

// Whole-process peak memory varies by a few MiB between machines and runs
// (allocator pages, Qt's own caches): CI's Mac measured 13 MiB above a local
// run. Allocators also round large allocations up to size classes (e.g.
// FreeBSD jemalloc rounds each 64,000,000-byte 4000x4000 image up to 64 MiB).
// The cache admission checks beside each measurement are exact on every
// platform; this slack keeps live-bytes peak checks from failing on allocator
// rounding or machine noise while still catching real budget breaches.
constexpr qint64 kMeasureSlack = 24LL * 1024 * 1024;
constexpr qint64 peakMemoryThreshold(qint64 budgetBytes) {
    return budgetBytes + kMeasureSlack + budgetBytes / 8;
}

static int run(int argc, char** argv) {
#ifdef Q_OS_WIN
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == "offscreen" && qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR"))
        qputenv("QT_QPA_FONTDIR", qgetenv("WINDIR") + "/Fonts");
#endif
    QApplication app(argc,argv);
    for (const auto* name : {"comic-chat-app", "icons/tosrv", "glyphs/action", "glyphs/say", "glyphs/printer"})
        if (ClassicArt::uiIcon(name).pixmap(32).isNull()) return 60;
    if (!QFontMetrics(app.font()).inFont('A')) return 15;
    if (!nativeBreaks()) return 39;
    ClassicArt art;
    if (!art.ready() || art.avatars.size()!=40 || art.backdrops.size()!=21 ||
        art.titles.size()!=16 || art.starring!="STARRING") return 1;
    const bool flipped = argc == 8 && QString::fromLocal8Bit(argv[1]) == "--render-flipped";
    if (argc == 8 && (flipped || QString::fromLocal8Bit(argv[1]) == "--render")) {
        auto actor = art.select(QString::fromLocal8Bit(argv[2]),{});
        if (!actor.pack) return 2;
        const int face=QString::fromLocal8Bit(argv[3]).toInt(), body=QString::fromLocal8Bit(argv[4]).toInt();
        if (face >= actor.pack->faces.size() || face < -1 || body < 0 || body >= actor.pack->bodies.size()) return 3;
        actor.face=face; actor.body=body;
        const int w=QString::fromLocal8Bit(argv[5]).toInt(),h=QString::fromLocal8Bit(argv[6]).toInt();
        if (w<=0 || h<=0 || w>2048 || h>2048) return 4;
        QImage im(w,h,QImage::Format_RGB32); im.fill(QColor(91,137,183));
        QPainter p(&im);
        art.drawActor(p,actor,{0,0,w,h},flipped); p.end();
        return im.save(QString::fromLocal8Bit(argv[7]),"BMP") ? 0 : 5;
    }
    auto hash=[](const QImage& im) {
        return QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(im.constBits()),im.sizeInBytes()),QCryptographicHash::Sha256);
    };
    QImage im(260,220,QImage::Format_RGB32); im.fill(QColor(91,137,183));
    const auto empty=hash(im);
    QFile catalogFile(":/classic/catalog.json");
    if (!catalogFile.open(QIODevice::ReadOnly)) return 44;
    const auto catalog=QJsonDocument::fromJson(catalogFile.readAll()).object();
    QSet<QByteArray> backdropHashes,avatarHashes;
    int detailedBackdrops=0;
    for (const auto& name : art.backdrops) {
        QPainter p(&im);
        art.drawBackdrop(p,name,im.rect(),{0,1,false}); p.end();
        backdropHashes.insert(hash(im));
        const auto record=catalog.value(name).toObject().value("records").toArray().at(0).toObject();
        const auto sizeField=record.value("size").toArray();
        const QSize base(sizeField.at(0).toInt(),sizeField.at(1).toInt());
        if (base.isEmpty()) return 45;
        if (record.contains("drawingHD")) {
            // Painted backdrops are drawn from the HD painting at every size,
            // smoothly scaled at the needed JPEG DCT scale; there is no 1x copy.
            if (record.contains("drawing")) return 46;
            ++detailedBackdrops;
            const QString hdPath = ":/classic/" + record.value("drawingHD").toString();
            // Bundled paintings may be JPEG XL that rebuilds the original JPEG.
            QByteArray hdBytes;
            if (QFile hdFile(hdPath); hdFile.open(QIODevice::ReadOnly)) hdBytes = hdFile.readAll();
            if (comic_art::isJxl(reinterpret_cast<const std::uint8_t*>(hdBytes.constData()), std::size_t(hdBytes.size()))) {
                std::vector<std::uint8_t> jpeg;
                if (!comic_art::jpegFromJxl(reinterpret_cast<const std::uint8_t*>(hdBytes.constData()),
                                            std::size_t(hdBytes.size()), 64u << 20, jpeg)) return 47;
                hdBytes = QByteArray(reinterpret_cast<const char*>(jpeg.data()), qsizetype(jpeg.size()));
            }
            const auto readAt = [&](QSize needed) -> QImage {
                QBuffer hdBuffer(&hdBytes);
                hdBuffer.open(QIODevice::ReadOnly);
                QImageReader reader(&hdBuffer, "JPG");
                const QSize full = reader.size();
                if (full.isEmpty()) return {};
                int denom = 1;
                if (!needed.isEmpty()) {
                    for (const int d : {8, 4, 2}) {
                        if (full.width() / d >= needed.width() && full.height() / d >= needed.height()) {
                            denom = d;
                            break;
                        }
                    }
                }
                if (denom > 1)
                    reader.setScaledSize(QSize(std::max(1, full.width() / denom), std::max(1, full.height() / denom)));
                return reader.read().convertToFormat(QImage::Format_RGB32);
            };
            QBuffer hdBuffer(&hdBytes);
            hdBuffer.open(QIODevice::ReadOnly);
            const QSize fullDetail = QImageReader(&hdBuffer, "JPG").size();
            const int scale = fullDetail.width() / base.width();
            if (scale < 2 || fullDetail.height() != scale * base.height()) return 47;
            QImage nativeSize(base, QImage::Format_RGB32);
            QPainter basePainter(&nativeSize);
            art.drawBackdrop(basePainter, name, nativeSize.rect(), {0, 1, false}); basePainter.end();
            const QImage detailNative = readAt(base);
            QImage smooth(base, QImage::Format_RGB32);
            QPainter smoothPainter(&smooth);
            smoothPainter.setRenderHint(QPainter::SmoothPixmapTransform);
            smoothPainter.drawImage(QRectF(smooth.rect()), detailNative, QRectF(detailNative.rect())); smoothPainter.end();
            if (nativeSize != smooth) return 46;
            const QSize logical(402, 258);
            QImage actual(logical * 2, QImage::Format_RGB32);
            actual.setDevicePixelRatio(2);
            actual.fill(Qt::magenta);
            QPainter painter(&actual);
            art.drawBackdrop(painter, name, QRect(QPoint(), logical), {-42, 2, false}); painter.end();
            const auto y = classic_panel::rounded(21. * base.height() / 258);
            const auto bottom = classic_panel::rounded(150. * base.height() / 258);
            const auto w = classic_panel::rounded(201. * base.width() / 402);
            const QSize zoomNeed(int(std::ceil(double(logical.width() * 2) * base.width() / w)),
                                 int(std::ceil(double(logical.height() * 2) * base.height() / (bottom - y))));
            const QImage detailZoom = readAt(zoomNeed);
            const qreal sx = qreal(detailZoom.width()) / base.width();
            const qreal sy = qreal(detailZoom.height()) / base.height();
            QImage reference(actual.size(), actual.format()); reference.setDevicePixelRatio(2);
            reference.fill(Qt::magenta);
            QPainter expected(&reference);
            expected.setRenderHint(QPainter::SmoothPixmapTransform);
            expected.drawImage(QRectF(QPointF(), QSizeF(logical)), detailZoom,
                               QRectF(0, y * sy, w * sx, (bottom - y) * sy)); expected.end();
            if (actual != reference) return 48;
        }
    }
    if (backdropHashes.size()!=21 || detailedBackdrops!=21 || backdropHashes.contains(empty)) return 6;
    // Icons are stored at 4x and smoothly shrunk to 40x40 when drawn. The
    // rounding of that shrink differs between x86 and ARM, so the exact
    // checksum is taken of the stored icon, and the drawn icon is compared
    // with a plain smooth scale of it within a small tolerance.
    const auto storedIcon=[&](const QString& avatar) {
        const auto* pack=art.avatarPack(avatar);
        return pack ? QImage(":/classic/"+pack->icon,"BMP").convertToFormat(QImage::Format_RGB32) : QImage();
    };
    const auto checksumOf=[](const QImage& image) {
        unsigned checksum=2166136261u;
        for (int y=0;y<image.height();++y) for (int x=0;x<image.width();++x)
            checksum=(checksum^(image.pixel(x,y)&0xffffff))*16777619u;
        return checksum;
    };
    // The drawn icon fills its centred box (the backdrop shows only outside
    // it) and keeps the stored icon's average colour. Both hold whatever
    // the platform's resampling rounds to.
    const auto drawnFaithfully=[&](const QImage& stored,const QImage& drawn) {
        if (stored.isNull()) return false;
        const QSize size=stored.size().scaled(drawn.size(),Qt::KeepAspectRatio);
        // Drawn centred, so an odd margin lands on a half pixel: round outwards.
        const QRect box=QRectF(QPointF((drawn.width()-size.width())/2.,(drawn.height()-size.height())/2.),QSizeF(size)).toAlignedRect();
        const QRect inner=box.adjusted(1,1,-1,-1);
        const QRgb backdrop=QColor(Qt::magenta).rgb()&0xffffff;
        double drawnSum[3]{}, storedSum[3]{};
        int inside=0;
        for (int y=0;y<drawn.height();++y) for (int x=0;x<drawn.width();++x) {
            const QRgb p=drawn.pixel(x,y);
            if (!box.contains(x,y) && (p&0xffffff)!=backdrop) return false;
            if (!inner.contains(x,y)) continue;
            if ((p&0xffffff)==backdrop) return false;
            drawnSum[0]+=qRed(p); drawnSum[1]+=qGreen(p); drawnSum[2]+=qBlue(p); ++inside;
        }
        for (int y=0;y<stored.height();++y) for (int x=0;x<stored.width();++x) {
            const QRgb p=stored.pixel(x,y);
            storedSum[0]+=qRed(p); storedSum[1]+=qGreen(p); storedSum[2]+=qBlue(p);
        }
        const double storedCount=double(stored.width())*stored.height();
        for (int c=0;c<3;++c)
            if (!inside || std::abs(drawnSum[c]/inside-storedSum[c]/storedCount)>24) return false;
        return true;
    };
    // RGB checksums of each registered colour AVB icon as stored, ordered by
    // the asset name.
    const std::array<unsigned,40> nativeIcons{0x90462a29,0xf34b391f,0xff45a4e4,0x427a3670,0xac7c3dcc,0x3174d6ee,0xa156303a,0x1f9f0b7c,0x44c126a3,0xf4c9eb23,0x5c1431fc,0xef2214a5,0x5d35c4f7,0x7e8bc52a,0x1fad98a9,0xc5e48d0d,0x50574d45,0xa3ddded8,0x807f7414,0x901988fb,0x6a57a6d1,0x324ec6ef,0x292a8d86,0x7764d8d3,0x3658ee6d,0x1c6a69fa,0xbb626681,0x54efd42f,0x6423fbc1,0x86cabd91,0x67209d0b,0xb27ab97f,0x38e55ba1,0xdbe6671f,0x70134766,0x86849c21,0x6e2a519e,0x88bac5b4,0x3488cb50,0x76104599};
    int poses=0, remasteredHeads=0, staleIcons=0;
    for (int index=0;index<art.avatars.size();++index) {
        const auto& name=art.avatars.at(index);
        ArtActor last;
        QImage icon(40,40,QImage::Format_RGB32);
        icon.fill(Qt::magenta);
        QPainter painter(&icon);
        art.drawOriginalIcon(painter,name,icon.rect());
        painter.end();
        const QImage stored=storedIcon(name);
        const unsigned checksum=checksumOf(stored);
        if (checksum!=nativeIcons[index]) { std::printf("icon %d 0x%08x\n",index,checksum); ++staleIcons; }
        if (!drawnFaithfully(stored,icon)) { std::printf("icon %d drawn unlike its stored art\n",index); return 28; }
        // No icon is a black and white drawing any more.
        {
            int tinted=0;
            for (int y=0;y<icon.height();++y) for (int x=0;x<icon.width();++x) {
                const QRgb p=icon.pixel(x,y);
                tinted+=std::abs(qRed(p)-qGreen(p))>12 || std::abs(qGreen(p)-qBlue(p))>12;
            }
            if (tinted<=40 && name!="xeno" && name!="scotty") return 27;
        }
        // The list and cast head is the remastered face, in colour.
        icon.fill(Qt::white);
        QPainter head(&icon); art.drawIcon(head,name,icon.rect()); head.end();
        int coloured=0;
        for (int y=0;y<icon.height();++y) for (int x=0;x<icon.width();++x) {
            const QRgb p=icon.pixel(x,y);
            coloured+=std::abs(qRed(p)-qGreen(p))>12 || std::abs(qGreen(p)-qBlue(p))>12;
        }
        if (coloured>40) ++remasteredHeads;
        // On a dark list no head sits on a white box. Heads are outlined in
        // white (up to 369 of 1600 pixels); a white box behind a whole-body
        // character was 514 to 1289.
        {
            QImage dark(40,40,QImage::Format_RGB32); dark.fill(Qt::black);
            QPainter d(&dark); art.drawIcon(d,name,dark.rect()); d.end();
            int white=0;
            for (int y=0;y<dark.height();++y) for (int x=0;x<dark.width();++x)
                white+=std::min({qRed(dark.pixel(x,y)),qGreen(dark.pixel(x,y)),qBlue(dark.pixel(x,y))})>235;
            if (white>440) { std::printf("%s head on a white box (%d white pixels)\n",qPrintable(name),white); return 29; }
        }
        for (const auto* line : {"", "Hello!", "i will", "LOL", ":-)", ":(", ";)", "!!!", "You will"}) {
            const auto actor=art.select(name,classicExpressions(line),last);
            if (!actor.pack || actor.body<0) return 7;
            last=actor;
            im.fill(QColor(91,137,183));
            QPainter p(&im); art.drawActor(p,actor,{0,0,im.width(),im.height()}); p.end();
            const auto value=hash(im);
            if (value==empty) return 8;
            if (!*line) avatarHashes.insert(value);
            ++poses;
        }
    }
    if (avatarHashes.size()!=40) return 9;
    if (staleIcons) return 25;
    if (remasteredHeads<20) { std::fprintf(stderr,"remastered heads: %d\n",remasteredHeads); return 26; }
    const QStringList editions{"artpack1/bolo","artpack1/cro","artpack1/denise","artpack1/lynnea"};
    if (art.alternateAvatars!=editions) return 40;
    const int expectedRecords[]{30,30,32,40};
    const unsigned editionIcons[]{0xff45a4e4,0x3174d6ee,0x1f9f0b7c,0x8fc938ba};
    for (int i=0;i<editions.size();++i) {
        const auto& edition=editions[i];
        const auto* alternate=art.avatarPack(edition);
        const auto* base=art.avatarPack(edition.section('/',1));
        if (!alternate || !base || base==alternate || alternate->wireName!=base->wireName ||
            alternate->faces.size()+alternate->bodies.size()!=expectedRecords[i]) return 41;
        QImage icon(40,40,QImage::Format_RGB32); icon.fill(Qt::magenta);
        QPainter painter(&icon); art.drawOriginalIcon(painter,edition,icon.rect()); painter.end();
        const QImage stored=storedIcon(edition);
        const unsigned checksum=checksumOf(stored);
        if (checksum!=editionIcons[i]) { std::printf("edition %d 0x%08x\n",i,checksum); return 42; }
        if (!drawnFaithfully(stored,icon)) { std::printf("edition %d drawn unlike its stored art\n",i); return 42; }
        for (int index=0;index<expectedRecords[i];++index) {
            auto actor=art.select(edition,{});
            if (index<alternate->faces.size()) actor.face=index;
            else actor.body=index-int(alternate->faces.size());
            im.fill(QColor(91,137,183));
            QPainter p(&im); art.drawActor(p,actor,{0,0,im.width(),im.height()}); p.end();
            if (hash(im)==empty) return 43;
        }
    }
    ComicCanvas canvas;
    canvas.resize(720,540);
    canvas.show();
    app.processEvents();
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--preview")
        return canvas.grab().save(QString::fromLocal8Bit(argv[2]),"PNG") ? 0 : 13;
    canvas.beginChannel();
    canvas.addMessage("Bolo","Hello!");
    canvas.addMessage("Buck",":)");
    if (canvas.panelCount()!=1) return 10;
    canvas.addMessage("Bolo","i will");
    if (canvas.panelCount()!=2) return 11;
    auto first=canvas.grab().toImage();
    canvas.setBackdrop("space");
    auto second=canvas.grab().toImage();
    if (first.isNull() || first==second || canvas.poseAt(1)!="happy") return 12;
    canvas.resize(190,540);
    canvas.addMessage("Anna",QString("a long, wrapped caption ").repeated(95));
    app.processEvents();
    if (canvas.messageCount()!=4 || canvas.grab().isNull() || canvas.height()<540) return 14;
    if (canvas.segmentCount()<=canvas.messageCount()) return 15;
    QString recovered;
    for(int i=3;i<canvas.segmentCount();++i) {
        auto text=canvas.segmentText(i);
        if(i>3) {if(!text.startsWith("..."))return 16;text.remove(0,3);}
        if(i+1<canvas.segmentCount()) {if(!text.endsWith("..."))return 16;text.chop(3);}
        recovered+=text;
    }
    recovered.remove(' ');
    QString source=canvas.messageAt(3).text;source.remove(' ');
    if(recovered!=source)return 17;
    canvas.resize(1000,600);canvas.beginChannel();
    canvas.addWireMessage("one","# Appears as Bolo");
    canvas.addWireMessage("one","(#G10:E11:M2) quiet");
    canvas.addWireMessage("one","(#G20:E21:M1) <Chr>");
    canvas.addWireMessage("two","(#G10:E11:M1) <Chr>");
    if(canvas.panelCount()!=1 || canvas.panelActorCount(0)!=2 || canvas.panelBalloonCount(0)!=1)return 18;
    canvas.addWireMessage("one","\001ACTION smiles\001");
    if(canvas.panelCount()!=2 || canvas.panelRect(0).topLeft()==canvas.titleRect().topLeft() ||
       canvas.panelRect(1).topLeft()==canvas.panelRect(0).topLeft() ||
       canvas.panelRect(0).height()!=canvas.panelRect(0).width())return 19;
    if(canvas.grab().isNull())return 20;
    canvas.displayData("one","#G20:E21:M3");
    canvas.forgetUser("one");
    canvas.addWireMessage("one","plain");
    if(canvas.messageAt(4).display)return 21;
    canvas.addWireMessage("one","(#G0E) malformed");
    if(canvas.messageAt(5).text!="(#G0E) malformed")return 22;
    canvas.beginChannel();
    canvas.prependHistory({{"artist","(#G20:E21:M3) replay","time","id"}});
    if(canvas.messageCount()!=1 || canvas.messageAt(0).mode!=classic_wire::Mode::think ||
       canvas.messageAt(0).text!="replay") return 23;
    QWidget viewport;
    viewport.resize(1000,600);
    ComicCanvas embedded(&viewport);
    embedded.resize(900,600);
    viewport.show();app.processEvents();
    const int oldCell=embedded.panelRect(0).width();
    viewport.resize(1000,360);app.processEvents();
    if (embedded.panelRect(0).width()==oldCell) return 24;
    canvas.beginChannel("Zoe");
    canvas.joinUser("Buck");
    canvas.joinUser("Anna");
    for (int i=0;i<14;++i) canvas.addMessage("Anna","Hello!");
    canvas.forgetUser("Anna");
    canvas.renameUser("Buck","Bolo");
    if (canvas.castNames(3)!=QStringList({"Zoe","Bolo"}) || !art.titles.contains(canvas.documentTitle())) return 26;
    // The cover follows the room: only who is here, and a returning speaker
    // is back ahead of the quieter Bolo.
    if (canvas.members()!=QStringList({"Zoe","Bolo"})) return 26;
    canvas.joinUser("Anna");
    if (canvas.castNames(3)!=QStringList({"Zoe","Anna","Bolo"})) return 26;
    const QImage title=canvas.grab(canvas.titleRect()).toImage();
    // The cover is framed like a panel and drawn in colour.
    if (title.isNull() || title.pixelColor(title.width()/2,0)!=Qt::black) return 27;
    {
        const QColor masthead=title.pixelColor(title.width()/50,title.height()/10);
        if (masthead.red()<100 || masthead.green()>90) return 27;
    }
    // Busy rooms: several people, long and short lines, every balloon style.
    {
        const char* lines[]={"Hi","Hello everyone, how are you all doing tonight?","LOL","No way!",
            "I was just thinking that the tide tables might be wrong again this week, honestly","ok",
            "Supercalifragilisticexpialidocious","What do you mean by that?","brb","See you on the boat at nine."};
        const char* people[]={"Anna","Bolo","Lynnea","Zed","Mira"};
        long long worst=0;
        for (const int width : {400,700,1100})
            for (int style=0;style<4;++style) {
                ComicCanvas busy;
                busy.resize(width,600);
                busy.setBubbleStyle(style);
                busy.beginChannel("Anna");
                unsigned seed=unsigned(width+style);
                for (int i=0;i<120;++i) {
                    seed=214013u*seed+2531011u;
                    busy.addMessage(people[(seed>>16)%5],lines[(seed>>20)%10]);
                }
                const auto covered=busy.balloonOverlap();
                std::fprintf(stderr,"width %d style %d panels %d overlap %lld\n",width,style,busy.panelCount(),covered);
                worst=std::max(worst,covered);
            }
        if (worst>0) return 61;
    }
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    int pages=0;
    {
        QPdfWriter writer(&buffer);
        writer.setResolution(144);
        writer.setPageSize(QPageSize(QPageSize::A5));
        pages=canvas.printDocument(writer);
    }
    if (pages<2 || !data.startsWith("%PDF") || !data.contains("/Count "+QByteArray::number(pages))) return 28;
    QByteArray selected;
    QBuffer selection(&selected);
    selection.open(QIODevice::WriteOnly);
    {
        QPdfWriter writer(&selection);
        writer.setResolution(144);
        writer.setPageSize(QPageSize(QPageSize::A5));
        QPageRanges ranges;
        ranges.addPage(2);
        ranges.addPage(pages);
        if (canvas.printDocument(writer,ranges,true)!=2) return 30;
    }
    if (!selected.contains("/Count 2")) return 31;
    if (argc==3 && QString::fromLocal8Bit(argv[1])=="--range-pdf") {
        QFile file(QString::fromLocal8Bit(argv[2]));
        if (!file.open(QIODevice::WriteOnly) || file.write(selected)!=selected.size()) return 32;
    }
    // A balloon takes a new line or a new panel before it splits a word that
    // would fit across a panel.
    const QStringList said{"joined #lighthouse","yes marvellously","coming?","absolutely not"};
    const QStringList words=said.join(' ').split(' ');
    for (int width=400;width<=1400;width+=50) {
        canvas.resize(width,600);
        canvas.beginChannel("reader");
        for (int i=0;i<24;++i) canvas.addMessage(i%3==0?"Al":i%3==1?"Jo":"Nina",said[(i+i/4)%said.size()]);
        for (int p=0;p<canvas.panelCount();++p)
            for (const auto& row:canvas.panelBalloonRows(p))
                for (const auto& word:row.split(' ',Qt::SkipEmptyParts))
                    if (!words.contains(word)) {
                        qWarning("split word '%s' at width %d",qPrintable(word),width);
                        return 60;
                    }
    }
    canvas.resize(205,360);
    canvas.beginChannel("reader");
    const QString url="https://Example.org/"+QString("CaseSensitivePath/").repeated(20)+"End";
    const QString styled=QChar(0x16)+QString("before ")+url+QChar(0x16)+" after";
    canvas.addMessage("writer",styled);
    if (canvas.messageAt(0).text.contains(QChar(0x16)) || canvas.segmentCount()<2) return 33;
    QString recoveredLink;
    int anchoredPanels=0;
    for (int i=0;i<canvas.segmentCount();++i) {
        const auto& part=canvas.segmentText(i);
        bool anchor=false;
        for (const auto& run:canvas.segmentFormats(i)) if (run.format.isAnchor()) {
            if (!run.format.fontItalic() || run.format.anchorHref()!=url) return 34;
            const auto chars=part.mid(run.start,run.length);
            if (chars.contains("...")) return 35;
            recoveredLink+=chars;
            anchor=true;
        }
        if (anchor) ++anchoredPanels;
    }
    if (anchoredPanels<2 || recoveredLink!=url) return 36;
    const QRect later=canvas.panelRect(1);
    bool foundLink=false;
    for (int y=later.top();!foundLink && y<later.center().y();y+=2)
        for (int x=later.left();!foundLink && x<later.right();x+=2)
            foundLink=canvas.linkAt({qreal(x),qreal(y)})==url;
    if (!foundLink) return 37;
    QString colors=QChar(3)+QString("04,12RED")+QChar(3)+QString(",5DEFAULT")+QChar(2)+"BOLD";
    const auto flags=comic_text::parse(colors);
    if (colors!="REDDEFAULTBOLD" || flags.size()!=3 ||
        flags.front().format.foreground().color()!=Qt::red ||
        flags.back().format.fontWeight()!=QFont::Bold) return 38;
    if (argc==3 && QString::fromLocal8Bit(argv[1])=="--pdf") {
        QFile file(QString::fromLocal8Bit(argv[2]));
        if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size()) return 29;
    }
    std::printf("%s: %d registered avatar renders, 21 backdrops, speaker grouping and widget redraw passed\n",
                qPrintable(QGuiApplication::platformName()),poses);

    // Test (b) / Finding 6: partial repaints at DPR 1.0, 1.25, 1.5 and 2.0 must
    // produce pixels identical to a full repaint (both tiled and single sub-rect).
    {
        ComicCanvas dprCanvas;
        const QString wantedTitle = dprCanvas.artwork().titles.front();
        do { dprCanvas.beginChannel("Bolo"); } while (dprCanvas.documentTitle() != wantedTitle);
        for (const char* who : {"Buck", "Anna", "Lynnea", "Denise", "Cro"}) dprCanvas.joinUser(who);
        dprCanvas.setBackdrop("santorini");
        dprCanvas.resize(721, 600);
        dprCanvas.relayout();
        const QDateTime fixedTime(QDate(2026, 12, 13), QTime(12, 0, 0), QTimeZone::utc());
        const char* speakers[] = {"Bolo", "Buck", "Anna", "Lynnea", "Denise", "Cro"};
        const char* lines[] = {"Hello!", "Look :)", "Really?!", "LOL!", "Oh no :(", "Wait!!!"};
        for (int i = 0; i < 18; ++i)
            dprCanvas.addMessage(speakers[i % 6], lines[(i * 5 + 1) % 6], fixedTime);
        dprCanvas.resize(721, std::max(600, dprCanvas.minimumHeight()));
        const QRect pageRect(0, 0, 721, 600);
        const int xs[] = {0, 77, 193, 331, 517, 721};
        const int ys[] = {0, 83, 197, 361, 600};
        for (const qreal dpr : {0.75, 1.0, 1.25, 1.5, 2.0}) {
            const QSize phys = (QSizeF(pageRect.size()) * dpr).toSize();
            QImage full(phys, QImage::Format_RGB32);
            full.setDevicePixelRatio(dpr);
            full.fill(Qt::magenta);
            dprCanvas.render(&full, QPoint(0, 0), QRegion(pageRect));

            QImage tiled(phys, QImage::Format_RGB32);
            tiled.setDevicePixelRatio(dpr);
            tiled.fill(Qt::magenta);
            for (int yi = 0; yi < 4; ++yi) {
                for (int xi = 0; xi < 5; ++xi) {
                    const QRect tile(xs[xi], ys[yi], xs[xi + 1] - xs[xi], ys[yi + 1] - ys[yi]);
                    dprCanvas.render(&tiled, tile.topLeft(), QRegion(tile));
                }
            }
            if (tiled != full) {
                std::fprintf(stderr, "Partial tiled repaint mismatch at dpr %.2f\n", dpr);
                return 62;
            }

            // Single partial repaint cutting across the cover and first panel.
            QImage partial = full;
            const QRect dirty(77, 83, 254, 278);
            {
                QPainter wipe(&partial);
                wipe.fillRect(dirty, Qt::magenta);
            }
            dprCanvas.render(&partial, dirty.topLeft(), QRegion(dirty));
            if (partial != full) {
                std::fprintf(stderr, "Single partial repaint mismatch at dpr %.2f\n", dpr);
                return 63;
            }
        }
    }

    // Test (c) / Findings 2, 4, 5: shrunk caches causing mid-prefetch eviction and
    // refused mask/image inserts must still render identically to an uncached render.
    {
        const QString wantedTitle = art.titles.front();
        art.setCacheLimits(0, 0, 0);
        const QDateTime fixedTime(QDate(2026, 12, 13), QTime(12, 0, 0), QTimeZone::utc());
        auto buildPage = [&](ComicCanvas& c) {
            do { c.beginChannel("Bolo"); } while (c.documentTitle() != wantedTitle);
            const char* cast[] = {"Bolo", "Buck", "Anna", "Lynnea", "Armando", "Denise", "Cro", "Dan", "Ginger", "Susan"};
            for (int i = 1; i < 10; ++i) c.joinUser(cast[i]);
            c.setBackdrop("santorini");
            c.resize(1200, 720);
            c.relayout();
            const char* lines[] = {"Hi!", "Look :)", "Really?!", "LOL!", "Oh no :(", "Wait!!!", "See ya ;)", "Whoa!"};
            for (int i = 0; i < 24; ++i) c.addMessage(cast[i % 10], lines[i % 8], fixedTime);
            c.resize(1200, std::max(720, c.minimumHeight()));
        };
        const QRect area(0, 0, 1200, 720);
        auto renderPage = [&](ComicCanvas& c) {
            QImage img(area.size() * 2, QImage::Format_RGB32);
            img.setDevicePixelRatio(2.0);
            img.fill(Qt::white);
            c.render(&img, QPoint(0, 0), QRegion(area));
            return img;
        };

        ComicCanvas normalCanvas, uncachedCanvas, evictedCanvas;
        buildPage(normalCanvas);
        buildPage(uncachedCanvas);
        buildPage(evictedCanvas);

        const QImage refNormal = renderPage(normalCanvas);
        // Zero-capacity caches: every insert is refused (uncached path).
        uncachedCanvas.setArtCacheLimits(0, 0, 0);
        const QImage refUncached = renderPage(uncachedCanvas);
        if (refUncached != refNormal) {
            std::fprintf(stderr, "Uncached (zero-limit) render differs from normal render\n");
            return 64;
        }

        // Pre-warm panel 0 (without rendering the cover) so Bolo's face drawing is
        // in images_ while portraits_ does not yet contain Bolo, then shrink caches
        // so Wave 1 evicts it mid-prefetch (Findings 2 & 4).
        const QRect p0 = evictedCanvas.panelRect(0);
        {
            QImage warm(area.size() * 2, QImage::Format_RGB32);
            warm.setDevicePixelRatio(2.0);
            warm.fill(Qt::white);
            evictedCanvas.render(&warm, p0.topLeft(), QRegion(p0));
        }
        evictedCanvas.setArtCacheLimits(2048, 2048, 2048);
        const QImage evictedFirst = renderPage(evictedCanvas);
        if (evictedFirst != refUncached) {
            std::fprintf(stderr, "Shrunk-cache mid-prefetch render differs from uncached render\n");
            return 65;
        }
        // Re-render the cover after restoring larger caches to verify no null
        // portrait was permanently cached in portraits_ due to eviction (Finding 4).
        evictedCanvas.setArtCacheLimits(64 * 1024, 64 * 1024, 64 * 1024);
        const QImage evictedSecond = renderPage(evictedCanvas);
        if (evictedSecond != refUncached) {
            std::fprintf(stderr, "Post-eviction portrait render differs (null portrait cached)\n");
            return 66;
        }

        // Finding 3 / 5: mask too large for prefetch mask budget must be skipped in
        // prepare() and left to the synchronous path, producing identical output.
        ClassicArt syncArt, prefArt, okArt;
        syncArt.setCacheLimits(64 * 1024, 64, 64 * 1024);
        prefArt.setCacheLimits(64 * 1024, 64, 64 * 1024);
        const ArtActor aOk = okArt.select("anna", classicExpressions("LOL!"));
        const ArtActor aSync = syncArt.select("anna", classicExpressions("LOL!"));
        const ArtActor aPref = prefArt.select("anna", classicExpressions("LOL!"));
        auto drawOne = [](ClassicArt& a, const ArtActor& actor, bool doPrepare, classic_panel::Rect rect = {0, 0, 260, 220}) {
            QImage img(rect.right * 2, rect.bottom * 2, QImage::Format_RGB32);
            img.setDevicePixelRatio(2.0);
            img.fill(QColor(91, 137, 183));
            if (doPrepare) {
                ClassicArt::Prefetch pf;
                pf.actors.push_back({actor, rect, 2.0});
                a.prepare(pf);
            }
            QPainter p(&img);
            a.drawActor(p, actor, rect);
            p.end();
            return img;
        };
        {
            ClassicArt::Prefetch pf;
            pf.actors.push_back({aPref, {0, 0, 260, 220}, 2.0});
            prefArt.prepare(pf);
            const auto stats = prefArt.cacheStats();
            if (stats.masks != 0 || stats.sprites != 0) {
                std::fprintf(stderr, "Oversized mask was built in prefetch (masks=%lld, sprites=%lld)\n",
                             static_cast<long long>(stats.masks), static_cast<long long>(stats.sprites));
                return 67;
            }
        }
        const QImage imOk = drawOne(okArt, aOk, false);
        const QImage imSync = drawOne(syncArt, aSync, false);
        const QImage imPref = drawOne(prefArt, aPref, false);
        if (imSync != imOk || imPref != imOk) {
            std::fprintf(stderr, "Oversized mask draw mismatch (sync==ok: %d, pref==ok: %d)\n",
                         int(imSync == imOk), int(imPref == imOk));
            return 67;
        }

        // Finding 2: a prefetch unit (outline + dependent paintings) exceeding the
        // sprite budget must not be prefetched at all, while smaller units still are,
        // and final synchronous output remains pixel-identical.
        {
            ClassicArt boundedArt;
            boundedArt.setCacheLimits(64 * 1024, 64 * 1024, 40);
            const ArtActor aBig = boundedArt.select("anna", classicExpressions("LOL!"));
            ClassicArt::Prefetch pfBig;
            pfBig.actors.push_back({aBig, {0, 0, 260, 220}, 2.0});
            boundedArt.prepare(pfBig);
            const auto sBig = boundedArt.cacheStats();
            if (sBig.sprites != 0 || sBig.masks != 0 || sBig.images != 0) {
                std::fprintf(stderr, "Oversized sprite unit was admitted to prefetch (img=%lld, mask=%lld, sprite=%lld)\n",
                             static_cast<long long>(sBig.images), static_cast<long long>(sBig.masks),
                             static_cast<long long>(sBig.sprites));
                return 69;
            }

            // Mixed batch: tiny actor fits 40 KiB sprite budget, large actor does not.
            ClassicArt::Prefetch pfMix;
            pfMix.actors.push_back({aBig, {0, 0, 24, 24}, 2.0});
            pfMix.actors.push_back({aBig, {0, 0, 260, 220}, 2.0});
            boundedArt.prepare(pfMix);
            const auto sMix = boundedArt.cacheStats();
            if (sMix.sprites == 0 || sMix.spritesKiB > 40) {
                std::fprintf(stderr, "Mixed prefetch violated sprite budget (sprites=%lld, spritesKiB=%lld)\n",
                             static_cast<long long>(sMix.sprites), static_cast<long long>(sMix.spritesKiB));
                return 70;
            }
            const QImage imBounded = drawOne(boundedArt, aBig, false);
            if (imBounded != imOk) {
                std::fprintf(stderr, "Skipped oversized unit synchronous draw mismatch\n");
                return 71;
            }

            // Combined Outline + dependent Painting unit exceeding budget even when
            // each individual sprite fits: a single-sprite budget rejects the 2-sprite unit.
            const ArtPack* annaPack = art.avatarPack("anna");
            if (annaPack && !annaPack->faces.isEmpty() && !annaPack->bodies.isEmpty()) {
                ArtPack unitPack;
                unitPack.flags = 1; // head draws mask outline + dependent painting
                ArtPose head = annaPack->faces.front();
                head.aura.clear();
                head.auraHD.clear();
                ArtPose body = annaPack->bodies.front();
                body.aura.clear();
                body.auraHD.clear();
                body.mask.clear();
                body.maskHD.clear();
                unitPack.faces.push_back(head);
                unitPack.bodies.push_back(body);
                const ArtActor unitActor{&unitPack, 0, 0};
                const auto parts = classic_panel::bodyBox(head.size, body.size,
                                                          body.cx + head.dx - head.cx,
                                                          body.cy + head.dy - head.cy,
                                                          {0, 0, 400, 400});
                const qsizetype headSpriteKiB = (qint64((parts.head.right - parts.head.left) * 2) *
                                                 qint64((parts.head.bottom - parts.head.top) * 2) * 4) / 1024 + 1;
                const qsizetype bodySpriteKiB = (qint64((parts.torso.right - parts.torso.left) * 2) *
                                                 qint64((parts.torso.bottom - parts.torso.top) * 2) * 4) / 1024 + 1;
                // Choose a budget > 1 head sprite (and < 2 head sprites, and < body sprite).
                if (headSpriteKiB > 10 && bodySpriteKiB > headSpriteKiB + headSpriteKiB / 2) {
                    const qsizetype tightBudget = headSpriteKiB + headSpriteKiB / 2;
                    ClassicArt unitArt;
                    unitArt.setCacheLimits(64 * 1024, 64 * 1024, tightBudget);
                    ClassicArt::Prefetch pfUnit;
                    pfUnit.actors.push_back({unitActor, {0, 0, 400, 400}, 2.0});
                    unitArt.prepare(pfUnit);
                    const auto sUnit = unitArt.cacheStats();
                    if (sUnit.sprites != 0) {
                        std::fprintf(stderr, "Combined outline+painting unit (%lld KiB) admitted under %lld KiB budget (sprites=%lld)\n",
                                     static_cast<long long>(headSpriteKiB * 2), static_cast<long long>(tightBudget),
                                     static_cast<long long>(sUnit.sprites));
                        return 76;
                    }
                }
            }
        }

        // Finding 6: sprite/outline cache keys include mask upscale (1 vs 4), so two
        // poses sharing identical mask bytes (one as base mask, one as HD mask) never collide.
        {
            const ArtPack* annaPack = art.avatarPack("anna");
            if (!annaPack || annaPack->bodies.isEmpty() ||
                annaPack->bodies.front().drawingHD.isEmpty() || annaPack->bodies.front().mask.isEmpty()) {
                std::fprintf(stderr, "Missing anna base mask for upscale cache-key test\n");
                return 72;
            }
            const ArtPose& base = annaPack->bodies.front();
            ArtPack synthPack;
            synthPack.flags = 0;
            ArtPose poseUp4 = base;
            poseUp4.mask = base.mask;
            poseUp4.maskHD.clear();
            poseUp4.aura = base.mask;
            poseUp4.auraHD.clear();
            ArtPose poseUp1 = base;
            poseUp1.mask.clear();
            poseUp1.maskHD = base.mask;
            poseUp1.aura.clear();
            poseUp1.auraHD = base.mask;
            synthPack.bodies.push_back(poseUp4);
            synthPack.bodies.push_back(poseUp1);
            const ArtActor actorUp4{&synthPack, -1, 0};
            const ArtActor actorUp1{&synthPack, -1, 1};

            ClassicArt ref4, ref1;
            const QImage im4Ref = drawOne(ref4, actorUp4, false);
            const QImage im1Ref = drawOne(ref1, actorUp1, false);
            if (im4Ref == im1Ref) {
                std::fprintf(stderr, "Expected upscale=4 and upscale=1 masks to differ\n");
                return 73;
            }

            // Synchronous shared cache: drawing actorUp4 first must not poison actorUp1.
            ClassicArt sharedSync;
            const QImage im4Sync = drawOne(sharedSync, actorUp4, false);
            const QImage im1Sync = drawOne(sharedSync, actorUp1, false);
            if (im4Sync != im4Ref || im1Sync != im1Ref) {
                std::fprintf(stderr, "Sprite/outline cache key collision on sync draw (up4=%d, up1=%d)\n",
                             int(im4Sync == im4Ref), int(im1Sync == im1Ref));
                return 74;
            }

            // Prefetched shared cache: batching both poses together must not collide.
            ClassicArt sharedPref;
            ClassicArt::Prefetch pf;
            pf.actors.push_back({actorUp4, {0, 0, 260, 220}, 2.0});
            pf.actors.push_back({actorUp1, {0, 0, 260, 220}, 2.0});
            sharedPref.prepare(pf);
            const QImage im4Pref = drawOne(sharedPref, actorUp4, false);
            const QImage im1Pref = drawOne(sharedPref, actorUp1, false);
            if (im4Pref != im4Ref || im1Pref != im1Ref) {
                std::fprintf(stderr, "Sprite/outline cache key collision on prepare() (up4=%d, up1=%d)\n",
                             int(im4Pref == im4Ref), int(im1Pref == im1Ref));
                return 75;
            }
        }
    }

    // Finding 7: panel cache invalidates when system time zone changes and nameTime is on.
#ifndef Q_OS_WIN
    {
        const QByteArray oldTz = qgetenv("TZ");
        const bool hadTz = qEnvironmentVariableIsSet("TZ");
        auto setTz = [](const char* tz) {
            setenv("TZ", tz, 1);
            tzset();
        };
        const QDateTime stamp(QDate(2026, 12, 13), QTime(12, 0, 0), QTimeZone::utc());
        setTz("UTC0");
        ComicCanvas tzCanvas;
        tzCanvas.resize(720, 400);
        tzCanvas.beginChannel("Bolo");
        tzCanvas.setNames(0, true, true);
        tzCanvas.addMessage("Bolo", "Time check", stamp);
        const QRect p0 = tzCanvas.panelRect(0);
        auto snap = [&](ComicCanvas& c) {
            QImage img(c.size(), QImage::Format_RGB32);
            img.fill(Qt::white);
            c.render(&img, p0.topLeft(), QRegion(p0));
            return img;
        };
        const QImage imgUtc = snap(tzCanvas);

        setTz("UTC-5");
        const QImage imgShifted = snap(tzCanvas);
        ComicCanvas freshCanvas;
        freshCanvas.resize(720, 400);
        freshCanvas.beginChannel("Bolo");
        freshCanvas.setNames(0, true, true);
        freshCanvas.addMessage("Bolo", "Time check", stamp);
        const QImage imgFreshShifted = snap(freshCanvas);

        if (hadTz) setenv("TZ", oldTz.constData(), 1);
        else unsetenv("TZ");
        tzset();

        if (imgUtc == imgShifted || imgShifted != imgFreshShifted) {
            std::fprintf(stderr, "Panel cache did not invalidate on time-zone change (utc==shifted: %d, shifted==fresh: %d)\n",
                         int(imgUtc == imgShifted), int(imgShifted == imgFreshShifted));
            return 68;
        }
    }
#endif

    // Busy-page pixel-identity test across DPR 1, 1.25, 1.5, 2 and 3 (also runs
    // under QT_SCALE_FACTOR=2 via classic_art_hidpi): cached/prefetched fast path
    // (both cold and warm) must match uncached direct reference rendering bit-for-bit.
    {
        const QString wantedTitle = art.titles.front();
        const QDateTime fixedTime(QDate(2026, 12, 13), QTime(12, 0, 0), QTimeZone::utc());
        const QRect pageRect(0, 0, 1441, 810);
        auto buildBusyPage = [&](ComicCanvas& c) {
            do { c.beginChannel("Bolo"); } while (c.documentTitle() != wantedTitle);
            const char* cast[] = {
                "Bolo", "Buck", "Anna", "Lynnea", "Hugh", "Veronica",
                "Denise", "Cro", "Dan", "Ginger", "Susan", "Mike",
            };
            for (int i = 1; i < 12; ++i) c.joinUser(cast[i]);
            c.setBackdrop("santorini");
            c.resize(pageRect.size());
            c.relayout();
            const char* lines[] = {
                "Hi!", "Look :)", "Really?!", "LOL!", "I will!",
                "Oh no :(", "Wait!!!", "See ya ;)", "You will?", "Whoa!",
            };
            int idx = 0;
            for (int round = 0; round < 10; ++round) {
                const int base = (round * 4) % 12;
                for (int s = 0; s < 4; ++s) {
                    const char* speaker = cast[(base + s) % 12];
                    const char* line = lines[idx % 10];
                    if (s == 3 && round % 2 == 0) {
                        c.addWireMessage(speaker, "(#G10:E11:M1) <Chr>", fixedTime);
                    } else if (idx % 11 == 3) {
                        c.addWireMessage(speaker, std::string("(#M2) ") + line, fixedTime);
                    } else if (idx % 11 == 7) {
                        c.addWireMessage(speaker, std::string("(#M3) ") + line, fixedTime);
                    } else if (round % 5 == 4 && s == 0) {
                        c.addWireMessage(speaker, "\001ACTION waves from the cliff\001", fixedTime);
                    } else {
                        c.addMessage(speaker, line, fixedTime);
                    }
                    ++idx;
                }
            }
            c.resize(pageRect.width(), std::max(pageRect.height(), c.minimumHeight()));
        };

        QWidget refViewport;
        refViewport.resize(pageRect.size());
        ComicCanvas refCanvas(&refViewport);
        buildBusyPage(refCanvas);
        refCanvas.setDirectRender(true);

        for (const qreal dpr : {1.0, 1.25, 1.5, 2.0, 3.0}) {
            QWidget fastViewport;
            fastViewport.resize(pageRect.size());
            ComicCanvas fastCanvas(&fastViewport);
            buildBusyPage(fastCanvas);

            const QSize phys(qRound(pageRect.width() * dpr), qRound(pageRect.height() * dpr));
            auto renderAt = [&](ComicCanvas& c) {
                QImage img(phys, QImage::Format_RGB32);
                img.setDevicePixelRatio(dpr);
                img.fill(Qt::white);
                c.render(&img, QPoint(0, 0), QRegion(pageRect));
                return img;
            };
            const QImage refImg = renderAt(refCanvas);
            const QImage fastCold = renderAt(fastCanvas);
            const QImage fastWarm = renderAt(fastCanvas);
            // Pixels that differ, and the largest channel difference.
            auto compare = [](const QImage& x, const QImage& y) {
                qint64 count = 0;
                int worst = 0;
                if (x.size() != y.size()) return std::pair<qint64, int>{-1, 255};
                for (int row = 0; row < x.height(); ++row) {
                    const auto* a = reinterpret_cast<const QRgb*>(x.constScanLine(row));
                    const auto* b = reinterpret_cast<const QRgb*>(y.constScanLine(row));
                    for (int col = 0; col < x.width(); ++col) {
                        if (((a[col] ^ b[col]) & 0xffffff) == 0) continue;
                        ++count;
                        worst = std::max({worst, std::abs(qRed(a[col]) - qRed(b[col])),
                                          std::abs(qGreen(a[col]) - qGreen(b[col])), std::abs(qBlue(a[col]) - qBlue(b[col]))});
                    }
                }
                return std::pair<qint64, int>{count, worst};
            };
            // Apple's text drawing gives the same glyphs in a cached tile as on the
            // page, so there the pages must match exactly. FreeType (Linux, BSD)
            // smooths text edges a little differently depending on the clip it is
            // drawn under, which main's direct drawing shows too (a partial repaint
            // differs from a full one): there only text edges may differ, a small
            // fraction of the page. Pictures, backdrops and outlines still match.
#ifdef Q_OS_MACOS
            const qint64 allowed = 0;
#else
            const qint64 allowed = qint64(phys.width()) * phys.height() / 200;
#endif
            const auto [coldCount, coldWorst] = compare(fastCold, refImg);
            const auto [warmCount, warmWorst] = compare(fastWarm, refImg);
            std::printf("busy page dpr %.2f (widget %.2f): %lld/%lld pixels differ cold (max %d), %lld warm (max %d)\n",
                        dpr, fastCanvas.devicePixelRatioF(), coldCount, qint64(phys.width()) * phys.height(),
                        coldWorst, warmCount, warmWorst);
            if (coldCount < 0 || coldCount > allowed) {
                std::fprintf(stderr, "Busy-page fast (cold) != direct reference at dpr %.2f (widget dpr %.2f)\n",
                             dpr, fastCanvas.devicePixelRatioF());
                return 77;
            }
            if (warmCount < 0 || warmCount > allowed) {
                std::fprintf(stderr, "Busy-page fast (warm) != direct reference at dpr %.2f (widget dpr %.2f)\n",
                             dpr, fastCanvas.devicePixelRatioF());
                return 78;
            }
        }
    }

    // JPEG DCT scaled-decode checks: small draws decode at a reduced DCT scale,
    // a later larger draw re-decodes at a larger scale (never upscaling the small
    // decode), and directRender matches bit-for-bit at every scale.
    {
        auto drawAt = [](ClassicArt& a, const ArtActor& actor, int w, int h) {
            QImage img(w, h, QImage::Format_RGB32);
            img.fill(QColor(91, 137, 183));
            QPainter p(&img);
            a.drawActor(p, actor, {0, 0, w, h});
            p.end();
            return img;
        };
        ClassicArt scaledArt, freshLarge, directArt;
        directArt.setDirectRender(true);
        const ArtActor aScaled = scaledArt.select("anna", classicExpressions("LOL!"));
        const ArtActor aFresh = freshLarge.select("anna", classicExpressions("LOL!"));
        const ArtActor aDirect = directArt.select("anna", classicExpressions("LOL!"));

        const QImage smallImg = drawAt(scaledArt, aScaled, 120, 120);
        const auto smallStats = scaledArt.cacheStats();
        const QImage smallDirect = drawAt(directArt, aDirect, 120, 120);
        if (smallImg != smallDirect) {
            std::fprintf(stderr, "Small scaled-decode actor != directRender\n");
            return 79;
        }

        const QImage largeAfterSmall = drawAt(scaledArt, aScaled, 1200, 1200);
        const QImage largeFresh = drawAt(freshLarge, aFresh, 1200, 1200);
        const auto largeStats = freshLarge.cacheStats();
        const QImage largeDirect = drawAt(directArt, aDirect, 1200, 1200);
        if (largeAfterSmall != largeFresh || largeAfterSmall != largeDirect) {
            std::fprintf(stderr, "Large actor after small decode != fresh/direct (fresh=%d, direct=%d)\n",
                         int(largeAfterSmall == largeFresh), int(largeAfterSmall == largeDirect));
            return 80;
        }
        // Small 120x120 draw must use a much smaller decoded plane than 1200x1200.
        if (smallStats.imagesKiB <= 0 || smallStats.imagesKiB * 4 >= largeStats.imagesKiB) {
            std::fprintf(stderr, "Expected small decode (%lld KiB) << large decode (%lld KiB)\n",
                         static_cast<long long>(smallStats.imagesKiB),
                         static_cast<long long>(largeStats.imagesKiB));
            return 81;
        }

        // Portrait scale upgrade: small 40x40 icon followed by large 400x400 icon.
        auto drawPortrait = [](ClassicArt& a, int side) {
            QImage img(side, side, QImage::Format_RGB32);
            img.fill(Qt::white);
            QPainter p(&img);
            a.drawIcon(p, "bolo", QRectF(0, 0, side, side));
            p.end();
            return img;
        };
        const QImage iconSmall = drawPortrait(scaledArt, 40);
        const QImage iconSmallDirect = drawPortrait(directArt, 40);
        const QImage iconLargeAfter = drawPortrait(scaledArt, 400);
        const QImage iconLargeFresh = drawPortrait(freshLarge, 400);
        const QImage iconLargeDirect = drawPortrait(directArt, 400);
        if (iconSmall != iconSmallDirect || iconLargeAfter != iconLargeFresh || iconLargeAfter != iconLargeDirect) {
            std::fprintf(stderr, "Portrait scale upgrade or directRender mismatch (small=%d, fresh=%d, direct=%d)\n",
                         int(iconSmall == iconSmallDirect), int(iconLargeAfter == iconLargeFresh),
                         int(iconLargeAfter == iconLargeDirect));
            return 82;
        }
    }

    // Independent review regressions (portrait crop decode scale, compact mask
    // coverage stroke preservation, portrait mono area sampling, and prefetch
    // base-mask memory budget). Run all four so each failure is reported.
    {
        auto appendLE16 = [](QByteArray& b, quint16 v) {
            b.append(char(v & 0xff));
            b.append(char((v >> 8) & 0xff));
        };
        auto appendLE32 = [](QByteArray& b, quint32 v) {
            for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xff));
        };
        auto putLE32 = [](QByteArray& b, qsizetype at, quint32 v) {
            for (int i = 0; i < 4; ++i) b[at + i] = char((v >> (8 * i)) & 0xff);
        };
        auto makeMono1Pixels = [](int w, int h, auto&& isOpaque) {
            const int stride = ((w + 31) / 32) * 4;
            // Palette is blackWhite (bit 0 = black/opaque, bit 1 = white/transparent).
            QByteArray pixels(qsizetype(stride) * h, char(0xff));
            auto* data = reinterpret_cast<uchar*>(pixels.data());
            for (int y = 0; y < h; ++y) {
                uchar* row = data + qsizetype(h - 1 - y) * stride; // bottom-up DIB
                for (int x = 0; x < w; ++x) {
                    if (isOpaque(x, y)) row[x >> 3] &= uchar(~(0x80 >> (x & 7)));
                }
            }
            return pixels;
        };
        auto makeMono1Bmp = [&](int w, int h, const QByteArray& pixels,
                                const QByteArray& palette = QByteArray::fromHex("00000000ffffff00")) {
            QByteArray out;
            const quint32 offBits = 14 + 40 + quint32(palette.size());
            const quint32 fileSize = offBits + quint32(pixels.size());
            out.reserve(qsizetype(fileSize));
            out.append("BM", 2);
            appendLE32(out, fileSize);
            appendLE16(out, 0);
            appendLE16(out, 0);
            appendLE32(out, offBits);
            appendLE32(out, 40);
            appendLE32(out, quint32(w));
            appendLE32(out, quint32(h));
            appendLE16(out, 1);
            appendLE16(out, 1);
            appendLE32(out, 0);
            appendLE32(out, quint32(pixels.size()));
            appendLE32(out, 0);
            appendLE32(out, 0);
            appendLE32(out, 2);
            appendLE32(out, 0);
            out += palette;
            out += pixels;
            return out;
        };
        auto encodeJpeg = [](const QImage& img, int quality = 95) {
            QByteArray bytes;
            QBuffer buf(&bytes);
            buf.open(QIODevice::WriteOnly);
            img.save(&buf, "JPG", quality);
            return bytes;
        };
        auto appendJ3Detail = [&](QByteArray& bmp, quint32 scale, int baseW, int baseH, const QByteArray& jpeg) {
            const qint64 dw = qint64(baseW) * scale, dh = qint64(baseH) * scale;
            const quint32 uncomp = quint32(((dw * 24 + 31) / 32) * 4 * dh);
            bmp.append("CCHAT-J3", 8);
            appendLE32(bmp, scale);
            appendLE32(bmp, uncomp);
            appendLE32(bmp, quint32(jpeg.size()));
            bmp += jpeg;
        };
        auto appendM1Detail = [&](QByteArray& bmp, quint32 scale, int baseW, int baseH, const QByteArray& monoPixels) {
            const qint64 dw = qint64(baseW) * scale, dh = qint64(baseH) * scale;
            const quint32 uncomp = quint32(((dw + 31) / 32) * 4 * dh);
            bmp.append("CCHAT-M1", 8);
            appendLE32(bmp, scale);
            appendLE32(bmp, uncomp);
            bmp += monoPixels;
        };
        struct SynthPose { QByteArray drawing, mask, aura; };
        auto buildAvb = [&](int flags, const std::vector<SynthPose>& faces, const std::vector<SynthPose>& bodies) {
            QByteArray avb;
            appendLE16(avb, 0x0081);
            appendLE16(avb, faces.empty() ? 1 : 2);
            appendLE16(avb, 0);
            appendLE16(avb, 2);
            appendLE16(avb, quint16(flags));
            std::vector<std::array<qsizetype, 3>> faceOffPos, bodyOffPos;
            if (!faces.empty()) {
                appendLE16(avb, 4);
                appendLE16(avb, quint16(faces.size()));
                for (size_t i = 0; i < faces.size(); ++i) {
                    const qsizetype base = avb.size();
                    faceOffPos.push_back({base, base + 4, base + 8});
                    avb.append(QByteArray(43, '\0'));
                }
            }
            if (!bodies.empty()) {
                appendLE16(avb, 5);
                appendLE16(avb, quint16(bodies.size()));
                for (size_t i = 0; i < bodies.size(); ++i) {
                    const qsizetype base = avb.size();
                    bodyOffPos.push_back({base, base + 4, base + 8});
                    avb.append(QByteArray(35, '\0'));
                }
            }
            appendLE16(avb, 6); // start of resources
            auto emitPlane = [&](qsizetype patchAt, const QByteArray& blob) {
                if (blob.isEmpty()) return;
                putLE32(avb, patchAt, quint32(avb.size()));
                avb += blob;
            };
            for (size_t i = 0; i < faces.size(); ++i) {
                emitPlane(faceOffPos[i][0], faces[i].drawing);
                emitPlane(faceOffPos[i][1], faces[i].mask);
                emitPlane(faceOffPos[i][2], faces[i].aura);
            }
            for (size_t i = 0; i < bodies.size(); ++i) {
                emitPlane(bodyOffPos[i][0], bodies[i].drawing);
                emitPlane(bodyOffPos[i][1], bodies[i].mask);
                emitPlane(bodyOffPos[i][2], bodies[i].aura);
            }
            return avb;
        };

        const QString prevAppName = QCoreApplication::applicationName();
        const bool prevTestMode = QStandardPaths::isTestModeEnabled();
        QCoreApplication::setApplicationName(QStringLiteral("classic_art_test_regressions"));
        QStandardPaths::setTestModeEnabled(true);
        const QString customFolder = ClassicArt::customArtFolder();
        auto cleanupFolder = [&] {
            if (customFolder.contains(QStringLiteral("classic_art_test_regressions")))
                QDir(customFolder).removeRecursively();
            QStandardPaths::setTestModeEnabled(prevTestMode);
            QCoreApplication::setApplicationName(prevAppName);
        };
        if (customFolder.contains(QStringLiteral("classic_art_test_regressions")))
            QDir(customFolder).removeRecursively();

        QTemporaryDir tmpDir;
        if (!tmpDir.isValid()) { cleanupFolder(); return 83; }

        auto installSynth = [&](ClassicArt& a, const QString& name, const QByteArray& avbBytes) -> bool {
            const QString filePath = tmpDir.filePath(name + QStringLiteral(".avb"));
            QFile f(filePath);
            if (!f.open(QIODevice::WriteOnly) || f.write(avbBytes) != avbBytes.size()) return false;
            f.close();
            QString err;
            const QString loaded = a.installArt(filePath, &err);
            if (loaded != name) {
                std::fprintf(stderr, "installArt(%s) failed: %s\n", qPrintable(name), qPrintable(err));
                return false;
            }
            return true;
        };

        int regressionFail = 0;
        const QByteArray tinyBodyBmp = makeMono1Bmp(16, 16, makeMono1Pixels(16, 16, [](int, int) { return true; }));
        auto currentLiveBytes = []() -> std::optional<qint64> {
#if defined(Q_OS_MACOS)
            malloc_statistics_t st{};
            malloc_zone_statistics(nullptr, &st);
            return qint64(st.size_in_use);
#elif defined(Q_OS_LINUX) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
            const struct mallinfo2 mi = mallinfo2();
            return qint64(mi.uordblks) + qint64(mi.hblkhd);
#elif defined(Q_OS_FREEBSD)
            uint64_t epoch = 1;
            size_t esz = sizeof(epoch), sz = sizeof(size_t), allocated = 0;
            if (mallctl("epoch", &epoch, &esz, &epoch, esz) == 0 &&
                mallctl("stats.allocated", &allocated, &sz, nullptr, 0) == 0)
                return qint64(allocated);
            return std::nullopt;
#else
            return std::nullopt;
#endif
        };
        auto measurePeakDeltaWith = [](auto&& fn, auto&& readLiveBytes) -> std::optional<qint64> {
            const std::optional<qint64> beforeBytes = readLiveBytes();
            if (!beforeBytes) {
                fn();
                return std::nullopt;
            }
            std::atomic<bool> done{false};
            std::atomic<bool> failed{false};
            std::atomic<qint64> peakBytes{*beforeBytes};
            std::thread sampler([&] {
                while (!done.load(std::memory_order_relaxed)) {
                    const std::optional<qint64> now = readLiveBytes();
                    if (!now) {
                        failed.store(true, std::memory_order_relaxed);
                        break;
                    }
                    qint64 prev = peakBytes.load(std::memory_order_relaxed);
                    while (*now > prev && !peakBytes.compare_exchange_weak(prev, *now, std::memory_order_relaxed)) {}
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
            });
            fn();
            done.store(true, std::memory_order_relaxed);
            sampler.join();
            const std::optional<qint64> afterBytes = readLiveBytes();
            if (failed.load(std::memory_order_relaxed) || !afterBytes) return std::nullopt;
            return std::max(peakBytes.load(), *afterBytes) - *beforeBytes;
        };
        auto measurePeakDeltaBytes = [&](auto&& fn) -> std::optional<qint64> {
            return measurePeakDeltaWith(fn, currentLiveBytes);
        };
        auto formatPeakDelta = [](const std::optional<qint64>& delta) -> QByteArray {
            if (!delta) return QByteArrayLiteral("skipped (unavailable)");
            return QByteArray::number(double(*delta) / (1024.0 * 1024.0), 'f', 1) + " MiB";
        };

        // Finding 1: 1024x1024 JPEG with a centered 256x256 face, displayed in a
        // 90x90 icon box (bounds 100x100 -> 5% inset -> 90x90 box). Must NOT decode
        // at 1/4 scale (64x64 cropped face enlarged to 90x90); must decode at >= 1/2 scale.
        {
            QImage faceImg(1024, 1024, QImage::Format_RGB32);
            faceImg.fill(Qt::white);
            for (int y = 384; y < 640; ++y) {
                auto* row = reinterpret_cast<QRgb*>(faceImg.scanLine(y));
                for (int x = 384; x < 640; ++x)
                    row[x] = ((x / 2) & 1) ? qRgb(220, 30, 30) : qRgb(30, 30, 220);
            }
            QByteArray draw = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return false; }));
            appendJ3Detail(draw, 8, 128, 128, encodeJpeg(faceImg, 95));
            QByteArray mask = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int x, int y) {
                return x >= 48 && x < 80 && y >= 48 && y < 80;
            }));
            appendM1Detail(mask, 8, 128, 128, makeMono1Pixels(1024, 1024, [](int x, int y) {
                return x >= 384 && x < 640 && y >= 384 && y < 640;
            }));
            const QByteArray avb = buildAvb(0, {{draw, mask, {}}}, {{tinyBodyBmp, {}, {}}});

            ClassicArt f1Art, f1PrepArt, f1Direct;
            f1Direct.setDirectRender(true);
            if (!installSynth(f1Art, QStringLiteral("reg_f1_crop"), avb) ||
                !installSynth(f1PrepArt, QStringLiteral("reg_f1_crop"), avb) ||
                !installSynth(f1Direct, QStringLiteral("reg_f1_crop"), avb)) {
                cleanupFolder();
                return 84;
            }
            auto renderBox90 = [](ClassicArt& a) {
                // 100x100 bounds with drawIcon's 5% inset produces a 90x90 icon box.
                QImage out(100, 100, QImage::Format_RGB32);
                out.fill(Qt::white);
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_f1_crop"), QRectF(0, 0, 100, 100));
                p.end();
                return out;
            };
            const QImage syncImg = renderBox90(f1Art);
            const auto stats = f1Art.cacheStats();
            ClassicArt::Prefetch pf;
            pf.portraits << QStringLiteral("reg_f1_crop");
            pf.portraitSize = QSize(90, 90);
            f1PrepArt.prepare(pf);
            const auto prepStats = f1PrepArt.cacheStats();
            const QImage prepImg = renderBox90(f1PrepArt);
            const QImage directImg = renderBox90(f1Direct);
            // 1/4 scale = 256x256 RGB32 = 257 KiB (64x64 face enlarged to 90x90).
            // 1/2 scale = 512x512 RGB32 = 1025 KiB (128x128 face downscaled to 90x90).
            const qsizetype minHalfScaleKiB = (512 * 512 * 4) / 1024 + 1;
            if (stats.imagesKiB < minHalfScaleKiB || prepStats.imagesKiB < minHalfScaleKiB ||
                syncImg != prepImg || syncImg != directImg) {
                std::fprintf(stderr,
                             "FAIL Finding 1 (portrait crop decode scale): sync imagesKiB=%lld, prep imagesKiB=%lld "
                             "(expected >= %lld for >=1/2 scale so 256x256 face is not enlarged to 90x90; "
                             "sync==prep=%d, sync==direct=%d)\n",
                             static_cast<long long>(stats.imagesKiB), static_cast<long long>(prepStats.imagesKiB),
                             static_cast<long long>(minHalfScaleKiB), int(syncImg == prepImg), int(syncImg == directImg));
                if (!regressionFail) regressionFail = 85;
            } else {
                std::printf("PASS Finding 1 (portrait crop decode scale): sync=%lld KiB, prep=%lld KiB\n",
                            static_cast<long long>(stats.imagesKiB), static_cast<long long>(prepStats.imagesKiB));
            }
        }

        // Finding 2: 1024x1024 mask rendered at 16x16 with an opaque vertical stripe
        // at x=12..19 (compact columns 3..4) must survive in both painting and outline.
        {
            QImage darkImg(1024, 1024, QImage::Format_RGB32);
            darkImg.fill(qRgb(0, 0, 180));
            QImage whiteImg(1024, 1024, QImage::Format_RGB32);
            whiteImg.fill(Qt::white);

            QByteArray darkDraw = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return false; }));
            appendJ3Detail(darkDraw, 8, 128, 128, encodeJpeg(darkImg, 95));
            QByteArray whiteDraw = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return false; }));
            appendJ3Detail(whiteDraw, 8, 128, 128, encodeJpeg(whiteImg, 95));

            QByteArray vStripeMask = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int x, int) {
                return x == 1 || x == 2;
            }));
            appendM1Detail(vStripeMask, 8, 128, 128, makeMono1Pixels(1024, 1024, [](int x, int) {
                return x >= 12 && x <= 19;
            }));
            QByteArray hStripeMask = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int y) {
                return y == 1 || y == 2;
            }));
            appendM1Detail(hStripeMask, 8, 128, 128, makeMono1Pixels(1024, 1024, [](int, int y) {
                return y >= 12 && y <= 19;
            }));

            // Body 0: vertical stripe mask only (tests painting coverage).
            // Body 1: vertical stripe aura only (tests outline coverage).
            // Body 2: horizontal stripe mask only (tests vertical-axis coverage).
            const QByteArray avb = buildAvb(0, {}, {
                {darkDraw, vStripeMask, {}},
                {whiteDraw, {}, vStripeMask},
                {darkDraw, hStripeMask, {}},
            });

            ClassicArt f2Art, f2Direct;
            f2Direct.setDirectRender(true);
            if (!installSynth(f2Art, QStringLiteral("reg_f2_stripe"), avb) ||
                !installSynth(f2Direct, QStringLiteral("reg_f2_stripe"), avb)) {
                cleanupFolder();
                return 84;
            }
            const ArtPack* pack = f2Art.avatarPack(QStringLiteral("reg_f2_stripe"));
            const ArtPack* directPack = f2Direct.avatarPack(QStringLiteral("reg_f2_stripe"));
            auto drawPose16 = [](ClassicArt& a, const ArtPack* p, int bodyIdx, QColor bg) {
                QImage out(16, 16, QImage::Format_RGB32);
                out.fill(bg);
                QPainter painter(&out);
                a.drawActor(painter, ArtActor{p, -1, bodyIdx}, {0, 0, 16, 16});
                painter.end();
                return out;
            };
            const QImage paintV = drawPose16(f2Art, pack, 0, Qt::white);
            const QImage paintVDir = drawPose16(f2Direct, directPack, 0, Qt::white);
            const QImage outlineV = drawPose16(f2Art, pack, 1, Qt::black);
            const QImage outlineVDir = drawPose16(f2Direct, directPack, 1, Qt::black);
            const QImage paintH = drawPose16(f2Art, pack, 2, Qt::white);
            const QImage paintHDir = drawPose16(f2Direct, directPack, 2, Qt::white);

            int paintVCol0Dark = 0, outlineVCol0Lit = 0, paintHRow0Dark = 0;
            for (int y = 0; y < 16; ++y) {
                const QRgb pv = paintV.pixel(0, y);
                if (qRed(pv) < 250 || qGreen(pv) < 250 || qBlue(pv) < 250) ++paintVCol0Dark;
                const QRgb ov = outlineV.pixel(0, y);
                if (qRed(ov) > 5 || qGreen(ov) > 5 || qBlue(ov) > 5) ++outlineVCol0Lit;
            }
            for (int x = 0; x < 16; ++x) {
                const QRgb ph = paintH.pixel(x, 0);
                if (qRed(ph) < 250 || qGreen(ph) < 250 || qBlue(ph) < 250) ++paintHRow0Dark;
            }
            if (paintVCol0Dark < 16 || outlineVCol0Lit < 16 || paintHRow0Dark < 16 ||
                paintV != paintVDir || outlineV != outlineVDir || paintH != paintHDir) {
                std::fprintf(stderr,
                             "FAIL Finding 2 (compact coverage stripe at 16x16): "
                             "paintVCol0Dark=%d/16, outlineVCol0Lit=%d/16, paintHRow0Dark=%d/16 "
                             "(directMatch=%d,%d,%d)\n",
                             paintVCol0Dark, outlineVCol0Lit, paintHRow0Dark,
                             int(paintV == paintVDir), int(outlineV == outlineVDir), int(paintH == paintHDir));
                if (!regressionFail) regressionFail = 86;
            } else {
                std::printf("PASS Finding 2 (compact coverage stripe at 16x16): "
                            "paintV=%d/16, outlineV=%d/16, paintH=%d/16\n",
                            paintVCol0Dark, outlineVCol0Lit, paintHRow0Dark);
            }
        }

        // Finding 3: Portrait mono sampling at 1/8 decode scale. A 4-pixel-wide red
        // strand occupying columns 8..11 of a 1024x1024 face (with a 768x768 blue
        // main face so 1/8 scale is legitimately selected for a 64x64 icon) must not
        // disappear from the portrait.
        {
            QImage faceImg(1024, 1024, QImage::Format_RGB32);
            faceImg.fill(Qt::white);
            for (int y = 128; y < 896; ++y) {
                auto* row = reinterpret_cast<QRgb*>(faceImg.scanLine(y));
                for (int x = 8; x <= 11; ++x) row[x] = qRgb(240, 0, 0);
                for (int x = 128; x < 896; ++x) row[x] = qRgb(0, 0, 220);
            }
            QByteArray draw = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return false; }));
            appendJ3Detail(draw, 8, 128, 128, encodeJpeg(faceImg, 95));
            QByteArray mask = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int x, int y) {
                return y >= 16 && y < 112 && (x == 1 || (x >= 16 && x < 112));
            }));
            appendM1Detail(mask, 8, 128, 128, makeMono1Pixels(1024, 1024, [](int x, int y) {
                return y >= 128 && y < 896 && ((x >= 8 && x <= 11) || (x >= 128 && x < 896));
            }));
            const QByteArray avb = buildAvb(0, {{draw, mask, {}}}, {{tinyBodyBmp, {}, {}}});

            ClassicArt f3Art, f3PrepArt, f3Direct;
            f3Direct.setDirectRender(true);
            if (!installSynth(f3Art, QStringLiteral("reg_f3_strand"), avb) ||
                !installSynth(f3PrepArt, QStringLiteral("reg_f3_strand"), avb) ||
                !installSynth(f3Direct, QStringLiteral("reg_f3_strand"), avb)) {
                cleanupFolder();
                return 84;
            }
            auto renderIcon64 = [](ClassicArt& a) {
                QImage out(64, 64, QImage::Format_RGB32);
                out.fill(Qt::white);
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_f3_strand"), QRectF(0, 0, 64, 64));
                p.end();
                return out;
            };
            const QImage iconSync = renderIcon64(f3Art);
            const auto f3Stats = f3Art.cacheStats();
            ClassicArt::Prefetch pf;
            pf.portraits << QStringLiteral("reg_f3_strand");
            pf.portraitSize = QSize(58, 58);
            f3PrepArt.prepare(pf);
            const QImage iconPrep = renderIcon64(f3PrepArt);
            const QImage iconDirect = renderIcon64(f3Direct);

            int redStrandPixels = 0;
            for (int y = 0; y < iconSync.height(); ++y) {
                for (int x = 0; x < iconSync.width(); ++x) {
                    const QRgb px = iconSync.pixel(x, y);
                    if (qRed(px) - qBlue(px) > 15 && qRed(px) - qGreen(px) > 15) ++redStrandPixels;
                }
            }
            // Confirm 1/8 decode scale was actually used (128x128 RGB32 = 65 KiB).
            const qsizetype eighthScaleKiB = (128 * 128 * 4) / 1024 + 1;
            if (f3Stats.imagesKiB != eighthScaleKiB || redStrandPixels < 10 ||
                iconSync != iconPrep || iconSync != iconDirect) {
                std::fprintf(stderr,
                             "FAIL Finding 3 (portrait mono 1/8 strand): imagesKiB=%lld (expected %lld), "
                             "redStrandPixels=%d (expected >= 10), sync==prep=%d, sync==direct=%d\n",
                             static_cast<long long>(f3Stats.imagesKiB), static_cast<long long>(eighthScaleKiB),
                             redStrandPixels, int(iconSync == iconPrep), int(iconSync == iconDirect));
                if (!regressionFail) regressionFail = 87;
            } else {
                std::printf("PASS Finding 3 (portrait mono 1/8 strand): imagesKiB=%lld, redStrandPixels=%d\n",
                            static_cast<long long>(f3Stats.imagesKiB), redStrandPixels);
            }
        }

        // Finding 4: Prefetching 8 distinct 2048x2048 custom base masks (without HD
        // masks) must not blow past the 192 MiB mask budget via 8192x8192 intermediates.
        {
            QImage bigSolid(4096, 4096, QImage::Format_RGB32);
            bigSolid.fill(qRgb(40, 80, 120));
            const QByteArray bigJpeg = encodeJpeg(bigSolid, 50);
            QByteArray draw2k = makeMono1Bmp(2048, 2048, makeMono1Pixels(2048, 2048, [](int, int) { return false; }));
            appendJ3Detail(draw2k, 2, 2048, 2048, bigJpeg);

            std::vector<SynthPose> eightBodies;
            eightBodies.reserve(8);
            const QByteArray baseMaskPixels = makeMono1Pixels(2048, 2048, [](int x, int y) {
                return x >= 256 && x < 1792 && y >= 256 && y < 1792;
            });
            for (int i = 0; i < 8; ++i) {
                QByteArray px = baseMaskPixels;
                // Flip a distinct pixel per pose so every mask has a unique SHA-256 key.
                px[i] = char(uchar(px[i]) ^ 0x80u);
                eightBodies.push_back({draw2k, makeMono1Bmp(2048, 2048, px), {}});
            }
            const QByteArray avb = buildAvb(0, {}, eightBodies);

            ClassicArt f4Art, f4Direct;
            f4Direct.setDirectRender(true);
            if (!installSynth(f4Art, QStringLiteral("reg_f4_budget"), avb) ||
                !installSynth(f4Direct, QStringLiteral("reg_f4_budget"), avb)) {
                cleanupFolder();
                return 84;
            }
            const ArtPack* pack = f4Art.avatarPack(QStringLiteral("reg_f4_budget"));
            const ArtPack* directPack = f4Direct.avatarPack(QStringLiteral("reg_f4_budget"));
            f4Art.setCacheLimits(64 * 1024, 192 * 1024, 64 * 1024);

            ClassicArt::Prefetch pf;
            for (int i = 0; i < 8; ++i)
                pf.actors.push_back({ArtActor{pack, -1, i}, {0, 0, 128, 128}, 1.0});

            const auto peakDeltaBytes = measurePeakDeltaBytes([&] { f4Art.prepare(pf); });
            const QByteArray peakStr = formatPeakDelta(peakDeltaBytes);
            const auto f4Stats = f4Art.cacheStats();
            if ((peakDeltaBytes && *peakDeltaBytes > peakMemoryThreshold(192LL * 1024 * 1024)) ||
                f4Stats.masks <= 0 || f4Stats.masksKiB > 192 * 1024) {
                std::fprintf(stderr,
                             "FAIL Finding 4 (prefetch 8x 2048x2048 base mask budget): "
                             "peak delta=%s, masks=%lld, masksKiB=%lld (limit 192.0 MiB)\n",
                             peakStr.constData(), static_cast<long long>(f4Stats.masks),
                             static_cast<long long>(f4Stats.masksKiB));
                if (!regressionFail) regressionFail = 88;
            } else {
                std::printf("PASS Finding 4 (prefetch 8x 2048x2048 base mask budget): "
                            "peak delta=%s (<= 192.0 MiB + slack, masksKiB=%lld)\n",
                            peakStr.constData(), static_cast<long long>(f4Stats.masksKiB));
            }
            // Also verify rendered output matches directRender after prefetch.
            QImage imFast(128, 128, QImage::Format_RGB32), imDir(128, 128, QImage::Format_RGB32);
            imFast.fill(Qt::white);
            imDir.fill(Qt::white);
            { QPainter p(&imFast); f4Art.drawActor(p, ArtActor{pack, -1, 0}, {0, 0, 128, 128}); }
            { QPainter p(&imDir); f4Direct.drawActor(p, ArtActor{directPack, -1, 0}, {0, 0, 128, 128}); }
            if (imFast != imDir) {
                std::fprintf(stderr, "FAIL Finding 4: prefetched 2048x2048 base mask render != directRender\n");
                if (!regressionFail) regressionFail = 89;
            }
        }

        // Round 2 Finding 1 (High): Four 4000x4000 maskless portrait JPEGs with
        // centered 160x160 faces requested at 100x100 must be budgeted at full
        // decode resolution so prefetch respects the 256 MiB image budget.
        {
            const QByteArray base500 = makeMono1Bmp(500, 500, makeMono1Pixels(500, 500, [](int, int) { return false; }));
            std::vector<QByteArray> avbs;
            avbs.reserve(4);
            {
                QImage face4k(4000, 4000, QImage::Format_RGB32);
                face4k.fill(Qt::white);
                for (int y = 1920; y < 2080; ++y) {
                    auto* row = reinterpret_cast<QRgb*>(face4k.scanLine(y));
                    for (int x = 1920; x < 2080; ++x) row[x] = qRgb(40, 180, 200);
                }
                const QByteArray baseJpeg = encodeJpeg(face4k, 75);
                for (int i = 0; i < 4; ++i) {
                    QByteArray jpg = baseJpeg;
                    // Distinct valid JPEG COM marker so each avatar gets a unique plane hash.
                    const char com[5] = {'\xff', '\xfe', '\x00', '\x03', char('0' + i)};
                    jpg.insert(jpg.size() - 2, com, 5);
                    QByteArray draw = base500;
                    appendJ3Detail(draw, 8, 500, 500, jpg);
                    avbs.push_back(buildAvb(0, {{draw, {}, {}}}, {{tinyBodyBmp, {}, {}}}));
                }
            }
            ClassicArt r2f1Art, r2f1Direct;
            r2f1Direct.setDirectRender(true);
            ClassicArt::Prefetch pf;
            pf.portraitSize = QSize(100, 100);
            for (int i = 0; i < 4; ++i) {
                const QString name = QStringLiteral("reg_r2_f1_%1").arg(i);
                if (!installSynth(r2f1Art, name, avbs[size_t(i)]) ||
                    !installSynth(r2f1Direct, name, avbs[size_t(i)])) {
                    cleanupFolder();
                    return 84;
                }
                pf.portraits << name;
            }
            avbs.clear();
            r2f1Art.setCacheLimits(256 * 1024, 192 * 1024, 128 * 1024);

            const auto peakDeltaBytes = measurePeakDeltaBytes([&] { r2f1Art.prepare(pf); });
            const QByteArray peakStr = formatPeakDelta(peakDeltaBytes);
            const bool budgetOk = !peakDeltaBytes || *peakDeltaBytes <= peakMemoryThreshold(256LL * 1024 * 1024);
            const auto stats = r2f1Art.cacheStats();
            const qsizetype fullOneKiB = (4000LL * 4000 * 4) / 1024 + 1;
            const bool cachedFull = stats.imagesKiB >= fullOneKiB && stats.imagesKiB <= 256 * 1024;

            QImage iconFast(100, 100, QImage::Format_RGB32), iconDirect(100, 100, QImage::Format_RGB32);
            iconFast.fill(Qt::white);
            iconDirect.fill(Qt::white);
            { QPainter p(&iconFast); r2f1Art.drawIcon(p, QStringLiteral("reg_r2_f1_0"), QRectF(0, 0, 100, 100)); }
            { QPainter p(&iconDirect); r2f1Direct.drawIcon(p, QStringLiteral("reg_r2_f1_0"), QRectF(0, 0, 100, 100)); }
            if (!budgetOk || !cachedFull || iconFast != iconDirect) {
                std::fprintf(stderr,
                             "FAIL R2 Finding 1 (maskless 4x 4000x4000 portrait prefetch budget): "
                             "peakDelta=%s, imagesKiB=%lld (expected [%lld..262144]), fast==direct=%d\n",
                             peakStr.constData(), static_cast<long long>(stats.imagesKiB),
                             static_cast<long long>(fullOneKiB), int(iconFast == iconDirect));
                if (!regressionFail) regressionFail = 90;
            } else {
                std::printf("PASS R2 Finding 1 (maskless 4x 4000x4000 portrait prefetch budget): "
                            "peakDelta=%s, imagesKiB=%lld\n",
                            peakStr.constData(), static_cast<long long>(stats.imagesKiB));
            }
        }

        // Round 2 Finding 2 (Medium): Differently sized portrait mask (4x) covering
        // the left half of each destination pixel and aura (8x) covering the right
        // half must combine at the larger source resolution before averaging -> alpha 255.
        {
            QImage redImg(1024, 1024, QImage::Format_RGB32);
            redImg.fill(qRgb(240, 0, 0));
            QByteArray draw = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return false; }));
            appendJ3Detail(draw, 8, 128, 128, encodeJpeg(redImg, 95));
            // 4x mask (512x512): covers left half of each 4x4 block corresponding to 1/8 decode (128x128).
            QByteArray mask = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return true; }));
            appendM1Detail(mask, 4, 128, 128, makeMono1Pixels(512, 512, [](int x, int) { return (x & 3) < 2; }));
            // 8x aura (1024x1024): covers right half of each 8x8 block corresponding to 1/8 decode (128x128).
            QByteArray aura = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return true; }));
            appendM1Detail(aura, 8, 128, 128, makeMono1Pixels(1024, 1024, [](int x, int) { return (x & 7) >= 4; }));
            const QByteArray avb = buildAvb(0, {{draw, mask, aura}}, {{tinyBodyBmp, {}, {}}});

            ClassicArt r2f2Art, r2f2Direct;
            r2f2Direct.setDirectRender(true);
            if (!installSynth(r2f2Art, QStringLiteral("reg_r2_f2_union"), avb) ||
                !installSynth(r2f2Direct, QStringLiteral("reg_r2_f2_union"), avb)) {
                cleanupFolder();
                return 84;
            }
            auto renderOnBlue = [](ClassicArt& a) {
                QImage out(64, 64, QImage::Format_RGB32);
                out.fill(qRgb(0, 0, 240));
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_r2_f2_union"), QRectF(0, 0, 64, 64));
                p.end();
                return out;
            };
            const QImage imgFast = renderOnBlue(r2f2Art);
            const QImage imgDir = renderOnBlue(r2f2Direct);
            const QRgb center = imgFast.pixel(32, 32);
            // If alpha is 255, center is pure red (blue ~ 0); if alpha is 192, blue leaks ~ 60.
            if (qBlue(center) > 10 || qRed(center) < 225 || imgFast != imgDir) {
                std::fprintf(stderr,
                             "FAIL R2 Finding 2 (4x mask + 8x aura union opacity): "
                             "center RGB=(%d,%d,%d) expected opaque red ~(240,0,0), fast==direct=%d\n",
                             qRed(center), qGreen(center), qBlue(center), int(imgFast == imgDir));
                if (!regressionFail) regressionFail = 91;
            } else {
                std::printf("PASS R2 Finding 2 (4x mask + 8x aura union opacity): center RGB=(%d,%d,%d)\n",
                            qRed(center), qGreen(center), qBlue(center));
            }
        }

        // Round 2 Finding 3 (Medium): Maskless portrait with an 8x8 colored square
        // straddling four JPEG 8x8 blocks (2x2 at 1/8 decode) requested for an 8x8
        // display must decode at full resolution instead of stopping at 1/2 (4x4 crop).
        {
            QImage sqImg(1024, 1024, QImage::Format_RGB32);
            sqImg.fill(Qt::white);
            for (int y = 508; y < 516; ++y) {
                auto* row = reinterpret_cast<QRgb*>(sqImg.scanLine(y));
                for (int x = 508; x < 516; ++x)
                    row[x] = (x & 1) ? qRgb(10, 10, 140) : qRgb(220, 40, 20);
            }
            QByteArray draw = makeMono1Bmp(128, 128, makeMono1Pixels(128, 128, [](int, int) { return false; }));
            appendJ3Detail(draw, 8, 128, 128, encodeJpeg(sqImg, 95));
            const QByteArray avb = buildAvb(0, {{draw, {}, {}}}, {{tinyBodyBmp, {}, {}}});

            ClassicArt r2f3Art, r2f3PrepArt, r2f3Direct;
            r2f3Direct.setDirectRender(true);
            if (!installSynth(r2f3Art, QStringLiteral("reg_r2_f3_sq8"), avb) ||
                !installSynth(r2f3PrepArt, QStringLiteral("reg_r2_f3_sq8"), avb) ||
                !installSynth(r2f3Direct, QStringLiteral("reg_r2_f3_sq8"), avb)) {
                cleanupFolder();
                return 84;
            }
            auto renderBox8 = [](ClassicArt& a) {
                // 9x9 bounds with 5% inset produces an 8x8 physical icon box.
                QImage out(9, 9, QImage::Format_RGB32);
                out.fill(Qt::white);
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_r2_f3_sq8"), QRectF(0, 0, 9, 9));
                p.end();
                return out;
            };
            const QImage syncImg = renderBox8(r2f3Art);
            const auto stats = r2f3Art.cacheStats();
            ClassicArt::Prefetch pf;
            pf.portraits << QStringLiteral("reg_r2_f3_sq8");
            pf.portraitSize = QSize(8, 8);
            r2f3PrepArt.prepare(pf);
            const auto prepStats = r2f3PrepArt.cacheStats();
            const QImage prepImg = renderBox8(r2f3PrepArt);
            const QImage directImg = renderBox8(r2f3Direct);
            // Full 1024x1024 RGB32 decode = 4097 KiB (1/2 decode is only 1025 KiB).
            const qsizetype fullScaleKiB = (1024LL * 1024 * 4) / 1024 + 1;
            if (stats.imagesKiB < fullScaleKiB || prepStats.imagesKiB < fullScaleKiB ||
                syncImg != prepImg || syncImg != directImg) {
                std::fprintf(stderr,
                             "FAIL R2 Finding 3 (maskless 8x8 straddling square): "
                             "sync imagesKiB=%lld, prep imagesKiB=%lld (expected >= %lld full scale), "
                             "sync==prep=%d, sync==direct=%d\n",
                             static_cast<long long>(stats.imagesKiB), static_cast<long long>(prepStats.imagesKiB),
                             static_cast<long long>(fullScaleKiB), int(syncImg == prepImg), int(syncImg == directImg));
                if (!regressionFail) regressionFail = 92;
            } else {
                std::printf("PASS R2 Finding 3 (maskless 8x8 straddling square): sync=%lld KiB, prep=%lld KiB\n",
                            static_cast<long long>(stats.imagesKiB), static_cast<long long>(prepStats.imagesKiB));
            }
        }

        // Round 2 Finding 4 (Medium): 3200x3200 8-bit indexed BMP base mask under a
        // 48 MiB mask budget must not exceed 48 MiB peak memory while building softMask.
        {
            auto makeIndexed8Bmp = [&](int w, int h) {
                const int stride = (w + 3) & ~3;
                QByteArray palette(256 * 4, '\0');
                // Index 0 = black (opaque), Index 1..255 = white (transparent).
                for (int i = 1; i < 256; ++i) {
                    palette[i * 4 + 0] = char(0xff);
                    palette[i * 4 + 1] = char(0xff);
                    palette[i * 4 + 2] = char(0xff);
                }
                QByteArray pixels(qsizetype(stride) * h, char(1));
                auto* data = reinterpret_cast<uchar*>(pixels.data());
                for (int y = 400; y < h - 400; ++y) {
                    uchar* row = data + qsizetype(h - 1 - y) * stride;
                    std::memset(row + 400, 0, size_t(w - 800));
                }
                QByteArray out;
                const quint32 offBits = 14 + 40 + quint32(palette.size());
                const quint32 fileSize = offBits + quint32(pixels.size());
                out.reserve(qsizetype(fileSize));
                out.append("BM", 2);
                appendLE32(out, fileSize);
                appendLE16(out, 0);
                appendLE16(out, 0);
                appendLE32(out, offBits);
                appendLE32(out, 40);
                appendLE32(out, quint32(w));
                appendLE32(out, quint32(h));
                appendLE16(out, 1);
                appendLE16(out, 8);
                appendLE32(out, 0);
                appendLE32(out, quint32(pixels.size()));
                appendLE32(out, 0);
                appendLE32(out, 0);
                appendLE32(out, 256);
                appendLE32(out, 0);
                out += palette;
                out += pixels;
                return out;
            };
            QImage smallSolid(128, 128, QImage::Format_RGB32);
            smallSolid.fill(qRgb(40, 120, 180));
            QByteArray draw = makeMono1Bmp(64, 64, makeMono1Pixels(64, 64, [](int, int) { return false; }));
            appendJ3Detail(draw, 2, 64, 64, encodeJpeg(smallSolid, 90));
            QByteArray avb = buildAvb(0, {}, {{draw, makeIndexed8Bmp(3200, 3200), {}}});

            ClassicArt r2f4Art, r2f4Direct;
            r2f4Direct.setDirectRender(true);
            if (!installSynth(r2f4Art, QStringLiteral("reg_r2_f4_idx"), avb) ||
                !installSynth(r2f4Direct, QStringLiteral("reg_r2_f4_idx"), avb)) {
                cleanupFolder();
                return 84;
            }
            avb.clear();
            const ArtPack* pack = r2f4Art.avatarPack(QStringLiteral("reg_r2_f4_idx"));
            const ArtPack* directPack = r2f4Direct.avatarPack(QStringLiteral("reg_r2_f4_idx"));
            r2f4Art.setCacheLimits(64 * 1024, 48 * 1024, 64 * 1024);

            ClassicArt::Prefetch pf;
            pf.actors.push_back({ArtActor{pack, -1, 0}, {0, 0, 128, 128}, 1.0});

            const auto peakDeltaBytes = measurePeakDeltaBytes([&] { r2f4Art.prepare(pf); });
            const QByteArray peakStr = formatPeakDelta(peakDeltaBytes);
            const auto prepStats = r2f4Art.cacheStats();
            const bool budgetOk = (!peakDeltaBytes || *peakDeltaBytes <= peakMemoryThreshold(48LL * 1024 * 1024)) &&
                                  prepStats.masks == 1 && prepStats.masksKiB <= 48 * 1024;
            QImage imFast(128, 128, QImage::Format_RGB32), imDir(128, 128, QImage::Format_RGB32);
            imFast.fill(Qt::white);
            imDir.fill(Qt::white);
            { QPainter p(&imFast); r2f4Art.drawActor(p, ArtActor{pack, -1, 0}, {0, 0, 128, 128}); }
            { QPainter p(&imDir); r2f4Direct.drawActor(p, ArtActor{directPack, -1, 0}, {0, 0, 128, 128}); }
            if (!budgetOk || imFast != imDir) {
                std::fprintf(stderr,
                             "FAIL R2 Finding 4 (3200x3200 8-bit indexed base mask 48 MiB budget): "
                             "peakDelta=%s, prep(masks=%lld, masksKiB=%lld), fast==direct=%d\n",
                             peakStr.constData(), static_cast<long long>(prepStats.masks),
                             static_cast<long long>(prepStats.masksKiB), int(imFast == imDir));
                if (!regressionFail) regressionFail = 93;
            } else {
                std::printf("PASS R2 Finding 4 (3200x3200 8-bit indexed base mask 48 MiB budget): "
                            "peakDelta=%s (prep masks=%lld, masksKiB=%lld, imgs=%lld, sprites=%lld)\n",
                            peakStr.constData(), static_cast<long long>(prepStats.masks),
                            static_cast<long long>(prepStats.masksKiB),
                            static_cast<long long>(prepStats.images),
                            static_cast<long long>(prepStats.sprites));
            }
        }

        // Round 3 Finding 1 (High): A 4000x4000 maskless JPEG with a colored face
        // filling the canvas, requested as a 100x100 icon under a 128 MiB image
        // budget, must never hold three full-size images (~183 MiB) during cutout.
        {
            QByteArray avb;
            {
                QImage fullFace(4000, 4000, QImage::Format_RGB32);
                fullFace.fill(qRgb(40, 180, 200));
                QByteArray draw = makeMono1Bmp(500, 500, makeMono1Pixels(500, 500, [](int, int) { return false; }));
                appendJ3Detail(draw, 8, 500, 500, encodeJpeg(fullFace, 75));
                avb = buildAvb(0, {{draw, {}, {}}}, {{tinyBodyBmp, {}, {}}});
            }
            ClassicArt r3f1Art, r3f1Tight, r3f1Direct;
            r3f1Direct.setDirectRender(true);
            if (!installSynth(r3f1Art, QStringLiteral("reg_r3_f1_full"), avb) ||
                !installSynth(r3f1Tight, QStringLiteral("reg_r3_f1_full"), avb) ||
                !installSynth(r3f1Direct, QStringLiteral("reg_r3_f1_full"), avb)) {
                cleanupFolder();
                return 84;
            }
            avb.clear();
            ClassicArt::Prefetch pf;
            pf.portraits << QStringLiteral("reg_r3_f1_full");
            pf.portraitSize = QSize(100, 100);
            r3f1Art.setCacheLimits(128 * 1024, 192 * 1024, 128 * 1024);
            r3f1Tight.setCacheLimits(120 * 1024, 192 * 1024, 128 * 1024);

            const auto peakDeltaBytes = measurePeakDeltaBytes([&] { r3f1Art.prepare(pf); });
            const QByteArray peakStr = formatPeakDelta(peakDeltaBytes);
            const auto stats = r3f1Art.cacheStats();
            r3f1Tight.prepare(pf);
            const auto tightStats = r3f1Tight.cacheStats();
            const qsizetype fullOneKiB = (4000LL * 4000 * 4) / 1024 + 1;
            const bool budgetOk = !peakDeltaBytes || *peakDeltaBytes <= peakMemoryThreshold(128LL * 1024 * 1024);
            const bool admittedOk = stats.imagesKiB >= fullOneKiB && stats.imagesKiB <= 128 * 1024 &&
                                    tightStats.images == 0;

            QImage iconFast(100, 100, QImage::Format_RGB32), iconDirect(100, 100, QImage::Format_RGB32);
            iconFast.fill(Qt::white);
            iconDirect.fill(Qt::white);
            { QPainter p(&iconFast); r3f1Art.drawIcon(p, QStringLiteral("reg_r3_f1_full"), QRectF(0, 0, 100, 100)); }
            { QPainter p(&iconDirect); r3f1Direct.drawIcon(p, QStringLiteral("reg_r3_f1_full"), QRectF(0, 0, 100, 100)); }
            if (!budgetOk || !admittedOk || iconFast != iconDirect) {
                std::fprintf(stderr,
                             "FAIL R3 Finding 1 (full-canvas 4000x4000 maskless portrait 128 MiB budget): "
                             "peakDelta=%s, imagesKiB=%lld, tightImgs=%lld, fast==direct=%d\n",
                             peakStr.constData(), static_cast<long long>(stats.imagesKiB),
                             static_cast<long long>(tightStats.images), int(iconFast == iconDirect));
                if (!regressionFail) regressionFail = 94;
            } else {
                std::printf("PASS R3 Finding 1 (full-canvas 4000x4000 maskless portrait 128 MiB budget): "
                            "peakDelta=%s, imagesKiB=%lld, tightImgs=%lld\n",
                            peakStr.constData(), static_cast<long long>(stats.imagesKiB),
                            static_cast<long long>(tightStats.images));
            }
        }

        // Round 3 Finding 2 (Medium): 128-wide drawing with a 256-wide mask
        // alternating opaque/transparent columns and a completely transparent
        // 384-wide aura must produce 50% coverage (alpha 128), not 85.
        {
            QImage redImg(128, 128, QImage::Format_RGB32);
            redImg.fill(qRgb(255, 0, 0));
            QByteArray draw;
            {
                QBuffer buf(&draw);
                buf.open(QIODevice::WriteOnly);
                redImg.save(&buf, "BMP");
            }
            const QByteArray mask = makeMono1Bmp(256, 256, makeMono1Pixels(256, 256, [](int x, int) {
                return (x & 1) == 0;
            }));
            const QByteArray aura = makeMono1Bmp(384, 384, makeMono1Pixels(384, 384, [](int, int) {
                return false;
            }));
            const QByteArray avb = buildAvb(0, {{draw, mask, aura}}, {{tinyBodyBmp, {}, {}}});

            ClassicArt r3f2Art, r3f2Direct;
            r3f2Direct.setDirectRender(true);
            if (!installSynth(r3f2Art, QStringLiteral("reg_r3_f2_ratio"), avb) ||
                !installSynth(r3f2Direct, QStringLiteral("reg_r3_f2_ratio"), avb)) {
                cleanupFolder();
                return 84;
            }
            auto renderOnBlack = [](ClassicArt& a) {
                QImage out(128, 128, QImage::Format_RGB32);
                out.fill(Qt::black);
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_r3_f2_ratio"), QRectF(0, 0, 128, 128));
                p.end();
                return out;
            };
            const QImage imgFast = renderOnBlack(r3f2Art);
            const QImage imgDir = renderOnBlack(r3f2Direct);
            const QRgb center = imgFast.pixel(64, 64);
            // Alpha 128 over black on pure red (255,0,0) produces red ~ 128 (85 on 9c3a446).
            if (std::abs(qRed(center) - 128) > 2 || qGreen(center) > 2 || qBlue(center) > 2 || imgFast != imgDir) {
                std::fprintf(stderr,
                             "FAIL R3 Finding 2 (128 draw / 256 alt mask / 384 empty aura coverage): "
                             "center RGB=(%d,%d,%d) expected ~(128,0,0), fast==direct=%d\n",
                             qRed(center), qGreen(center), qBlue(center), int(imgFast == imgDir));
                if (!regressionFail) regressionFail = 95;
            } else {
                std::printf("PASS R3 Finding 2 (128 draw / 256 alt mask / 384 empty aura coverage): "
                            "center RGB=(%d,%d,%d)\n",
                            qRed(center), qGreen(center), qBlue(center));
            }
        }

        const QByteArray solidRedPal = QByteArray::fromHex("0000ff000000ff00");
        auto makeSolidRed1Bmp = [&](int w, int h) {
            const qsizetype stride = ((qsizetype(w) + 31) / 32) * 4;
            return makeMono1Bmp(w, h, QByteArray(stride * h, '\0'), solidRedPal);
        };

        // Round 4 Finding 1 (High): Sweep must not overflow signed 64-bit for
        // legacy BMP widths 2,100,000 / 2,100,001 / 2,100,011 (LCM > INT64_MAX)
        // or the corresponding vertical heights.
        {
            QByteArray avb;
            {
                const QByteArray draw = makeSolidRed1Bmp(2100000, 1);
                QByteArray mPx(qsizetype(((2100001 + 31) / 32) * 4), char(0xff));
                mPx[2100000 >> 3] = char(uchar(mPx[2100000 >> 3]) & uchar(~(0x80u >> (2100000 & 7))));
                const QByteArray mask = makeMono1Bmp(2100001, 1, mPx);
                const QByteArray aura = makeMono1Bmp(2100011, 1, QByteArray(qsizetype(((2100011 + 31) / 32) * 4), char(0xff)));
                avb = buildAvb(0, {{draw, mask, aura}}, {{tinyBodyBmp, {}, {}}});
            }

            ClassicArt r4f1Art, r4f1Direct;
            r4f1Direct.setDirectRender(true);
            if (!installSynth(r4f1Art, QStringLiteral("reg_r4_f1_ovfh"), avb) ||
                !installSynth(r4f1Direct, QStringLiteral("reg_r4_f1_ovfh"), avb)) {
                cleanupFolder();
                return 84;
            }
            avb.clear();
            auto renderOnBlack = [](ClassicArt& a) {
                QImage out(32, 32, QImage::Format_RGB32);
                out.fill(Qt::black);
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_r4_f1_ovfh"), QRectF(0, 0, 32, 32));
                p.end();
                return out;
            };
            const QImage imgFast = renderOnBlack(r4f1Art);
            const QImage imgDir = renderOnBlack(r4f1Direct);
            const QRgb center = imgFast.pixel(16, 16);
            if (qRed(center) < 250 || qGreen(center) > 2 || qBlue(center) > 2 || imgFast != imgDir) {
                std::fprintf(stderr,
                             "FAIL R4 Finding 1H (2100000/2100001/2100011x1 sweep overflow): "
                             "center RGB=(%d,%d,%d) expected (255,0,0), fast==direct=%d\n",
                             qRed(center), qGreen(center), qBlue(center), int(imgFast == imgDir));
                if (!regressionFail) regressionFail = 96;
            } else {
                std::printf("PASS R4 Finding 1H (2100000/2100001/2100011x1 sweep overflow): center RGB=(%d,%d,%d)\n",
                            qRed(center), qGreen(center), qBlue(center));
            }
        }

        // Round 4 Finding 2 (Medium): 32,768x1 drawing with 32,767x1 and 32,766x1
        // monochrome planes must account for sweep scratch vectors and not be
        // admitted under a 512 KiB budget.
        {
            const QByteArray draw = makeSolidRed1Bmp(32768, 1);
            const QByteArray mask = makeMono1Bmp(32767, 1, QByteArray(qsizetype(((32767 + 31) / 32) * 4), '\0'));
            const QByteArray aura = makeMono1Bmp(32766, 1, QByteArray(qsizetype(((32766 + 31) / 32) * 4), char(0xff)));
            const QByteArray avb = buildAvb(0, {{draw, mask, aura}}, {{tinyBodyBmp, {}, {}}});

            ClassicArt r4f2Tight, r4f2Ok, r4f2Direct;
            r4f2Direct.setDirectRender(true);
            if (!installSynth(r4f2Tight, QStringLiteral("reg_r4_f2_scratch"), avb) ||
                !installSynth(r4f2Ok, QStringLiteral("reg_r4_f2_scratch"), avb) ||
                !installSynth(r4f2Direct, QStringLiteral("reg_r4_f2_scratch"), avb)) {
                cleanupFolder();
                return 84;
            }
            ClassicArt::Prefetch pf;
            pf.portraits << QStringLiteral("reg_r4_f2_scratch");
            pf.portraitSize = QSize(64, 64);
            r4f2Tight.setCacheLimits(512, 1024, 1024);
            r4f2Tight.prepare(pf);
            const auto tightStats = r4f2Tight.cacheStats();
            r4f2Ok.setCacheLimits(1536, 1024, 1024);
            r4f2Ok.prepare(pf);
            const auto okStats = r4f2Ok.cacheStats();
            QImage imFast(32, 32, QImage::Format_RGB32), imDir(32, 32, QImage::Format_RGB32);
            imFast.fill(Qt::black);
            imDir.fill(Qt::black);
            { QPainter p(&imFast); r4f2Ok.drawIcon(p, QStringLiteral("reg_r4_f2_scratch"), QRectF(0, 0, 32, 32)); }
            { QPainter p(&imDir); r4f2Direct.drawIcon(p, QStringLiteral("reg_r4_f2_scratch"), QRectF(0, 0, 32, 32)); }
            if (tightStats.images != 0 || okStats.images != 1 || imFast != imDir) {
                std::fprintf(stderr,
                             "FAIL R4 Finding 2 (32768x1 sweep scratch 512 KiB budget): "
                             "tightImgs=%lld (expected 0), okImgs=%lld (expected 1), fast==direct=%d\n",
                             static_cast<long long>(tightStats.images), static_cast<long long>(okStats.images),
                             int(imFast == imDir));
                if (!regressionFail) regressionFail = 97;
            } else {
                std::printf("PASS R4 Finding 2 (32768x1 sweep scratch 512 KiB budget): "
                            "tightImgs=%lld, okImgs=%lld, okImgKiB=%lld\n",
                            static_cast<long long>(tightStats.images), static_cast<long long>(okStats.images),
                            static_cast<long long>(okStats.imagesKiB));
            }
        }

        // Round 4 Finding 3 (Medium): Peak-memory threshold must cover jemalloc
        // size-class rounding (two 64,000,000-byte images round to 2 * 64 MiB =
        // 128 MiB before incidental allocations and platform noise) while still
        // rejecting a 3-image breach (~183 MiB).
        {
            constexpr qint64 budget128 = 128LL * 1024 * 1024;
            constexpr qint64 twoJemallocPlusNoise = 2LL * 64 * 1024 * 1024 + kMeasureSlack + 1024 * 1024;
            constexpr qint64 threeImageBreach = 3LL * 64000000;
            const qint64 threshold128 = peakMemoryThreshold(budget128);
            if (twoJemallocPlusNoise > threshold128 || threeImageBreach <= threshold128) {
                std::fprintf(stderr,
                             "FAIL R4 Finding 3 (jemalloc 64 MiB size-class rounding slack): "
                             "2*64MiB+slack+1MiB=%.1f MiB, breach=%.1f MiB, threshold=%.1f MiB\n",
                             double(twoJemallocPlusNoise) / (1024.0 * 1024.0),
                             double(threeImageBreach) / (1024.0 * 1024.0),
                             double(threshold128) / (1024.0 * 1024.0));
                if (!regressionFail) regressionFail = 98;
            } else {
                std::printf("PASS R4 Finding 3 (jemalloc 64 MiB size-class rounding slack): threshold=%.1f MiB\n",
                            double(threshold128) / (1024.0 * 1024.0));
            }
        }

        // Round 4 Finding 4 (Medium): Memory measurement must return an optional
        // (never silently return 0 on failure) and detect reused heap buffers
        // via live allocator bytes rather than RSS.
        {
            const auto failedImmediate = measurePeakDeltaWith([] {}, []() -> std::optional<qint64> { return std::nullopt; });
            std::atomic<int> calls{0};
            const auto failedLate = measurePeakDeltaWith(
                [] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); },
                [&]() -> std::optional<qint64> { return calls.fetch_add(1) == 0 ? std::optional<qint64>(1024) : std::nullopt; });
            // Warm and free a 16 MiB QImage buffer, then reallocate it to confirm
            // live-bytes measurement detects reuse even when RSS does not grow.
            {
                QImage warm(2048, 2048, QImage::Format_RGB32);
                warm.fill(qRgb(90, 90, 90));
            }
            QRgb sink = 0;
            const auto reuseDelta = measurePeakDeltaBytes([&] {
                QImage reused(2048, 2048, QImage::Format_RGB32);
                reused.fill(qRgb(165, 165, 165));
                sink = reused.pixel(2047, 2047);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            });
            const bool reuseOk = sink == qRgb(165, 165, 165) &&
                                 (!reuseDelta || *reuseDelta >= 12LL * 1024 * 1024);
            if (failedImmediate.has_value() || failedLate.has_value() || !reuseOk) {
                std::fprintf(stderr,
                             "FAIL R4 Finding 4 (live-bytes optional & reuse): "
                             "failImm=%d, failLate=%d, reuseDelta=%s\n",
                             int(failedImmediate.has_value()), int(failedLate.has_value()),
                             formatPeakDelta(reuseDelta).constData());
                if (!regressionFail) regressionFail = 99;
            } else {
                std::printf("PASS R4 Finding 4 (live-bytes optional & reuse): reuseDelta=%s\n",
                            formatPeakDelta(reuseDelta).constData());
            }
        }

        // Round 4 Finding 5 (Low): 1x1 drawing, 6002x6002 half-dark mask and
        // 6003x6003 empty aura must round exact 50% coverage to alpha 128, not 127.
        // These planes are over Qt's default 128 MB image reader limit on some
        // Qt versions; lift it for this check only, since it tests the arithmetic.
        {
            const int savedLimit = QImageReader::allocationLimit();
            QImageReader::setAllocationLimit(0);
            struct RestoreLimit { int v; ~RestoreLimit() { QImageReader::setAllocationLimit(v); } } restoreLimit{savedLimit};
            QByteArray avb;
            {
                const QByteArray draw = makeSolidRed1Bmp(1, 1);
                const qsizetype mStride = ((6002 + 31) / 32) * 4;
                QByteArray mRow(mStride, char(0xff));
                std::memset(mRow.data(), 0, 3001 / 8);
                mRow[3001 / 8] = char(0xffu >> (3001 & 7)); // bit 7 cleared -> 3001 dark pixels
                QByteArray mPx(mStride * 6002, Qt::Uninitialized);
                for (int y = 0; y < 6002; ++y) std::memcpy(mPx.data() + qsizetype(y) * mStride, mRow.constData(), size_t(mStride));
                const QByteArray mask = makeMono1Bmp(6002, 6002, mPx);
                const qsizetype aStride = ((6003 + 31) / 32) * 4;
                const QByteArray aura = makeMono1Bmp(6003, 6003, QByteArray(aStride * 6003, char(0xff)));
                avb = buildAvb(0, {{draw, mask, aura}}, {{tinyBodyBmp, {}, {}}});
            }

            ClassicArt r4f5Art, r4f5Direct;
            r4f5Direct.setDirectRender(true);
            if (!installSynth(r4f5Art, QStringLiteral("reg_r4_f5_half"), avb) ||
                !installSynth(r4f5Direct, QStringLiteral("reg_r4_f5_half"), avb)) {
                cleanupFolder();
                return 84;
            }
            avb.clear();
            auto renderOnBlack = [](ClassicArt& a) {
                QImage out(32, 32, QImage::Format_RGB32);
                out.fill(Qt::black);
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_r4_f5_half"), QRectF(0, 0, 32, 32));
                p.end();
                return out;
            };
            const QImage imgFast = renderOnBlack(r4f5Art);
            const QImage imgDir = renderOnBlack(r4f5Direct);
            const QRgb center = imgFast.pixel(16, 16);
            if (qRed(center) != 128 || qGreen(center) != 0 || qBlue(center) != 0 || imgFast != imgDir) {
                std::fprintf(stderr,
                             "FAIL R4 Finding 5 (1x1 / 6002x6002 half-dark / 6003x6003 empty exact 128): "
                             "center RGB=(%d,%d,%d) expected (128,0,0), fast==direct=%d\n",
                             qRed(center), qGreen(center), qBlue(center), int(imgFast == imgDir));
                if (!regressionFail) regressionFail = 100;
            } else {
                std::printf("PASS R4 Finding 5 (1x1 / 6002x6002 half-dark / 6003x6003 empty exact 128): "
                            "center RGB=(%d,%d,%d)\n",
                            qRed(center), qGreen(center), qBlue(center));
            }
        }

        // Round 4 Finding 1V (High): Vertical sweep overflow 1x2,100,000 / 1x2,100,001 / 1x2,100,011.
        // Run after the other R4 checks so any crash on unfixed code still reports them.
        {
            QByteArray avb;
            {
                const QByteArray draw = makeSolidRed1Bmp(1, 2100000);
                QByteArray mPx(qsizetype(4) * 2100001, char(0xff));
                // Bottom-up DIB: y = 2,100,000 is DIB row 0.
                mPx[0] = char(0x7f);
                const QByteArray mask = makeMono1Bmp(1, 2100001, mPx);
                const QByteArray aura = makeMono1Bmp(1, 2100011, QByteArray(qsizetype(4) * 2100011, char(0xff)));
                avb = buildAvb(0, {{draw, mask, aura}}, {{tinyBodyBmp, {}, {}}});
            }

            ClassicArt r4f1vArt, r4f1vDirect;
            r4f1vDirect.setDirectRender(true);
            if (!installSynth(r4f1vArt, QStringLiteral("reg_r4_f1_ovfv"), avb) ||
                !installSynth(r4f1vDirect, QStringLiteral("reg_r4_f1_ovfv"), avb)) {
                cleanupFolder();
                return 84;
            }
            avb.clear();
            auto renderOnBlack = [](ClassicArt& a) {
                QImage out(32, 32, QImage::Format_RGB32);
                out.fill(Qt::black);
                QPainter p(&out);
                a.drawIcon(p, QStringLiteral("reg_r4_f1_ovfv"), QRectF(0, 0, 32, 32));
                p.end();
                return out;
            };
            const QImage imgFast = renderOnBlack(r4f1vArt);
            const QImage imgDir = renderOnBlack(r4f1vDirect);
            const QRgb center = imgFast.pixel(16, 16);
            if (qRed(center) < 250 || qGreen(center) > 2 || qBlue(center) > 2 || imgFast != imgDir) {
                std::fprintf(stderr,
                             "FAIL R4 Finding 1V (1x2100000/1x2100001/1x2100011 sweep overflow): "
                             "center RGB=(%d,%d,%d) expected (255,0,0), fast==direct=%d\n",
                             qRed(center), qGreen(center), qBlue(center), int(imgFast == imgDir));
                if (!regressionFail) regressionFail = 96;
            } else {
                std::printf("PASS R4 Finding 1V (1x2100000/1x2100001/1x2100011 sweep overflow): center RGB=(%d,%d,%d)\n",
                            qRed(center), qGreen(center), qBlue(center));
            }
        }

        // Synthetic 8x backdrop (CCHAT-J3): DCT scale selection (1/8, 1/4, 1/2, 1/1),
        // prefetch budget admission/rejection, 4096 tile cap, fractional DPR, and
        // exact fast == directRender equality at every scale and camera crop.
        {
            auto buildBgb = [&](const QByteArray& drawingBlob) {
                QByteArray bgb;
                appendLE16(bgb, 0x0081);
                appendLE16(bgb, 3); // backdrop
                appendLE16(bgb, 2);
                appendLE16(bgb, 258); // tag: backdrop
                appendLE16(bgb, 6);   // payload size
                const qsizetype offPos = bgb.size();
                appendLE32(bgb, 0);   // offset patched below
                bgb.append('\0');     // fmt = 0 (BMP + optional detail)
                bgb.append('\0');     // pal = 0
                appendLE16(bgb, 6);   // start-data
                putLE32(bgb, offPos, quint32(bgb.size()));
                bgb += drawingBlob;
                return bgb;
            };
            auto installSynthBgb = [&](ClassicArt& a, const QString& name, const QByteArray& bgbBytes) -> bool {
                const QString filePath = tmpDir.filePath(name + QStringLiteral(".bgb"));
                QFile f(filePath);
                if (!f.open(QIODevice::WriteOnly) || f.write(bgbBytes) != bgbBytes.size()) return false;
                f.close();
                QString err;
                const QString loaded = a.installArt(filePath, &err);
                if (loaded != name) {
                    std::fprintf(stderr, "installArt(%s.bgb) failed: %s\n", qPrintable(name), qPrintable(err));
                    return false;
                }
                return true;
            };

            // 350x350 base -> 2800x2800 8x JPEG with distinctive colour gradient & grid.
            QImage bd8x(2800, 2800, QImage::Format_RGB32);
            for (int y = 0; y < 2800; ++y) {
                auto* row = reinterpret_cast<QRgb*>(bd8x.scanLine(y));
                for (int x = 0; x < 2800; ++x) {
                    const bool gridLine = (x % 140) < 6 || (y % 140) < 6;
                    row[x] = gridLine ? qRgb(20, 30, 50)
                                      : qRgb((x * 255) / 2800, (y * 255) / 2800, ((x + y) * 127) / 2800);
                }
            }
            QByteArray draw = makeMono1Bmp(350, 350, makeMono1Pixels(350, 350, [](int x, int y) {
                return ((x + y) & 1) == 0;
            }));
            appendJ3Detail(draw, 8, 350, 350, encodeJpeg(bd8x, 90));
            const QByteArray bgb = buildBgb(draw);
            const QString bdName = QStringLiteral("reg_bd8x");

            ClassicArt bdArt, bdZoomFresh, bdPrep, bdBudget, bdCap, bdDirect;
            bdDirect.setDirectRender(true);
            if (!installSynthBgb(bdArt, bdName, bgb) ||
                !installSynthBgb(bdZoomFresh, bdName, bgb) ||
                !installSynthBgb(bdPrep, bdName, bgb) ||
                !installSynthBgb(bdBudget, bdName, bgb) ||
                !installSynthBgb(bdCap, bdName, bgb) ||
                !installSynthBgb(bdDirect, bdName, bgb)) {
                cleanupFolder();
                return 84;
            }
            auto renderBd = [&](ClassicArt& a, QSize logical, qreal dpr, classic_panel::Camera cam) {
                const QSize phys = (QSizeF(logical) * dpr).toSize();
                QImage out(phys, QImage::Format_RGB32);
                out.setDevicePixelRatio(dpr);
                out.fill(Qt::magenta);
                QPainter p(&out);
                a.drawBackdrop(p, bdName, QRect(QPoint(), logical), cam);
                p.end();
                return out;
            };

            // 1. 320x320 DPR 1 zoom 1 -> 1/8 DCT decode (350x350 = 480 KiB).
            const qsizetype kiB8 = (350LL * 350 * 4) / 1024 + 1;
            const qsizetype kiB4 = (700LL * 700 * 4) / 1024 + 1;
            const qsizetype kiB2 = (1400LL * 1400 * 4) / 1024 + 1;
            const qsizetype kiB1 = (2800LL * 2800 * 4) / 1024 + 1;

            const QImage im8Fast = renderBd(bdArt, {320, 320}, 1.0, {0, 1, false});
            const auto st8 = bdArt.cacheStats();
            const QImage im8Dir = renderBd(bdDirect, {320, 320}, 1.0, {0, 1, false});

            // 2. 320x320 DPR 1 zoom 2 -> 1/4 DCT decode (700x700 = 1915 KiB).
            const QImage im4Fast = renderBd(bdArt, {320, 320}, 1.0, {-42, 2, false});
            const QImage im4Fresh = renderBd(bdZoomFresh, {320, 320}, 1.0, {-42, 2, false});
            const auto st4 = bdZoomFresh.cacheStats();
            const QImage im4Dir = renderBd(bdDirect, {320, 320}, 1.0, {-42, 2, false});

            // 3. 350x350 DPR 2 zoom 2 -> 1/2 DCT decode (1400x1400 = 7657 KiB).
            ClassicArt bdHalf;
            if (!installSynthBgb(bdHalf, bdName, bgb)) { cleanupFolder(); return 84; }
            const QImage im2Fast = renderBd(bdHalf, {350, 350}, 2.0, {-42, 2, false});
            const auto st2 = bdHalf.cacheStats();
            const QImage im2Dir = renderBd(bdDirect, {350, 350}, 2.0, {-42, 2, false});

            // 4. 350x350 DPR 3 zoom 2 -> 1/1 full DCT decode (2800x2800 = 30626 KiB).
            ClassicArt bdFull;
            if (!installSynthBgb(bdFull, bdName, bgb)) { cleanupFolder(); return 84; }
            const QImage im1Fast = renderBd(bdFull, {350, 350}, 3.0, {-42, 2, false});
            const auto st1 = bdFull.cacheStats();
            const QImage im1Dir = renderBd(bdDirect, {350, 350}, 3.0, {-42, 2, false});

            // 5. Prefetch at 320x320 zoom 1 uses 1/8 scale and matches direct.
            {
                ClassicArt::Prefetch pf;
                pf.backdrops.push_back({bdName, QRect(0, 0, 320, 320), {0, 1, false}, QSize(320, 320)});
                bdPrep.prepare(pf);
            }
            const auto stPrep = bdPrep.cacheStats();
            const QImage imPrep = renderBd(bdPrep, {320, 320}, 1.0, {0, 1, false});

            // 6. Prefetch budget: 16 MiB rejects full 2800x2800 (30 MiB) but admits 1/8 (480 KiB).
            bdBudget.setCacheLimits(16 * 1024, 16 * 1024, 16 * 1024);
            {
                ClassicArt::Prefetch pfBig;
                pfBig.backdrops.push_back({bdName, QRect(0, 0, 350, 350), {-42, 2, false}, QSize(1050, 1050)});
                bdBudget.prepare(pfBig);
            }
            const auto stReject = bdBudget.cacheStats();
            {
                ClassicArt::Prefetch pfSmall;
                pfSmall.backdrops.push_back({bdName, QRect(0, 0, 320, 320), {0, 1, false}, QSize(320, 320)});
                bdBudget.prepare(pfSmall);
            }
            const auto stAdmit = bdBudget.cacheStats();
            // Synchronous draw of the rejected full-scale request still matches direct.
            const QImage imBudgetBig = renderBd(bdBudget, {350, 350}, 3.0, {-42, 2, false});

            // 7. 4096 cap: >4096 physical width never caches a sprite tile, still matches direct.
            {
                ClassicArt::Prefetch pfCap;
                pfCap.backdrops.push_back({bdName, QRect(0, 0, 4100, 4), {0, 1, false}, QSize(4100, 4)});
                bdCap.prepare(pfCap);
            }
            const auto stCapPrep = bdCap.cacheStats();
            const QImage imCapFast = renderBd(bdCap, {4100, 4}, 1.0, {0, 1, false});
            const auto stCapDraw = bdCap.cacheStats();
            const QImage imCapDir = renderBd(bdDirect, {4100, 4}, 1.0, {0, 1, false});

            // 8. Fractional DPR (1.25 and 1.5) matches direct bit-for-bit.
            const QImage imFrac125Fast = renderBd(bdArt, {261, 261}, 1.25, {-42, 2, false});
            const QImage imFrac125Dir = renderBd(bdDirect, {261, 261}, 1.25, {-42, 2, false});
            const QImage imFrac150Fast = renderBd(bdArt, {261, 261}, 1.5, {-42, 2, false});
            const QImage imFrac150Dir = renderBd(bdDirect, {261, 261}, 1.5, {-42, 2, false});

            const bool scalesOk = st8.imagesKiB == kiB8 && st4.imagesKiB == kiB4 &&
                                  st2.imagesKiB == kiB2 && st1.imagesKiB == kiB1;
            const bool prepOk = stPrep.imagesKiB == kiB8 && stPrep.sprites == 1 &&
                                stReject.images == 0 && stReject.sprites == 0 &&
                                stAdmit.images == 1 && stAdmit.imagesKiB == kiB8 && stAdmit.sprites == 1;
            const bool capOk = stCapPrep.sprites == 0 && stCapDraw.sprites == 0 && imCapFast == imCapDir;
            const bool exactOk = im8Fast == im8Dir && im8Fast == imPrep &&
                                 im4Fast == im4Fresh && im4Fast == im4Dir &&
                                 im2Fast == im2Dir && im1Fast == im1Dir && imBudgetBig == im1Dir &&
                                 imFrac125Fast == imFrac125Dir && imFrac150Fast == imFrac150Dir;
            if (!scalesOk || !prepOk || !capOk || !exactOk) {
                std::fprintf(stderr,
                             "FAIL synthetic 8x backdrop: scalesOk=%d (1/8=%lld/%lld 1/4=%lld/%lld 1/2=%lld/%lld 1/1=%lld/%lld) "
                             "prepOk=%d (prepImg=%lld rej=%lld/%lld adm=%lld/%lld) capOk=%d exactOk=%d\n",
                             int(scalesOk),
                             static_cast<long long>(st8.imagesKiB), static_cast<long long>(kiB8),
                             static_cast<long long>(st4.imagesKiB), static_cast<long long>(kiB4),
                             static_cast<long long>(st2.imagesKiB), static_cast<long long>(kiB2),
                             static_cast<long long>(st1.imagesKiB), static_cast<long long>(kiB1),
                             int(prepOk), static_cast<long long>(stPrep.imagesKiB),
                             static_cast<long long>(stReject.images), static_cast<long long>(stReject.sprites),
                             static_cast<long long>(stAdmit.imagesKiB), static_cast<long long>(stAdmit.sprites),
                             int(capOk), int(exactOk));
                if (!regressionFail) regressionFail = 101;
            } else {
                std::printf("PASS synthetic 8x backdrop: DCT 1/8=%lld 1/4=%lld 1/2=%lld 1/1=%lld KiB, budget/4096/fracDPR exact\n",
                            static_cast<long long>(st8.imagesKiB), static_cast<long long>(st4.imagesKiB),
                            static_cast<long long>(st2.imagesKiB), static_cast<long long>(st1.imagesKiB));
            }
        }

        cleanupFolder();
        if (regressionFail) return regressionFail;
    }
    return 0;
}

int main(int argc, char** argv) {
    // Most checks return a bare code; name it so a CI log says which one failed.
    const int code = run(argc, argv);
    if (code) std::fprintf(stderr, "classic_art_test: check %d failed\n", code);
    return code;
}
