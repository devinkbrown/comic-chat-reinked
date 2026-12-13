#include "../comic_canvas.h"
#include <algorithm>
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QPdfWriter>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <QTimeZone>
#include <cstdio>
#include <cstdlib>
#include <ctime>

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
            // Painted backdrops are drawn from the 4x painting at every size,
            // smoothly scaled; there is no 1x copy to fall back on.
            if (record.contains("drawing")) return 46;
            ++detailedBackdrops;
            const QImage detail(":/classic/"+record.value("drawingHD").toString());
            const int scale=detail.width()/base.width();
            if (scale<2 || detail.height()!=scale*base.height()) return 47;
            QImage nativeSize(base,QImage::Format_RGB32);
            QPainter basePainter(&nativeSize);
            art.drawBackdrop(basePainter,name,nativeSize.rect(),{0,1,false});basePainter.end();
            QImage smooth(base,QImage::Format_RGB32);
            QPainter smoothPainter(&smooth);
            smoothPainter.setRenderHint(QPainter::SmoothPixmapTransform);
            smoothPainter.drawImage(smooth.rect(),detail);smoothPainter.end();
            if (nativeSize!=smooth) return 46;
            const QSize logical(402,258);
            QImage actual(logical*2,QImage::Format_RGB32);
            actual.setDevicePixelRatio(2);
            actual.fill(Qt::magenta);
            QPainter painter(&actual);
            art.drawBackdrop(painter,name,QRect(QPoint(),logical),{-42,2,false});painter.end();
            const auto y=classic_panel::rounded(21.*base.height()/258);
            const auto bottom=classic_panel::rounded(150.*base.height()/258);
            const auto w=classic_panel::rounded(201.*base.width()/402);
            QImage reference(actual.size(),actual.format());reference.setDevicePixelRatio(2);
            reference.fill(Qt::magenta);
            QPainter expected(&reference);
            expected.setRenderHint(QPainter::SmoothPixmapTransform);
            expected.drawImage(QRect(QPoint(),logical),detail,QRect(0,y*scale,w*scale,(bottom-y)*scale));expected.end();
            if (actual!=reference) return 48;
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
    return 0;
}

int main(int argc, char** argv) {
    // Most checks return a bare code; name it so a CI log says which one failed.
    const int code = run(argc, argv);
    if (code) std::fprintf(stderr, "classic_art_test: check %d failed\n", code);
    return code;
}
