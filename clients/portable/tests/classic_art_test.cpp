#include "../comic_canvas.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QPdfWriter>
#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <cstdio>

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

int main(int argc, char** argv) {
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
        const QImage base(":/classic/"+record.value("drawing").toString());
        if (base.isNull()) return 45;
        QImage nativeSize(base.size(),QImage::Format_RGB32);
        QPainter basePainter(&nativeSize);
        art.drawBackdrop(basePainter,name,nativeSize.rect(),{0,1,false});basePainter.end();
        if (nativeSize!=base.convertToFormat(QImage::Format_RGB32)) return 46;
        if (record.contains("drawingHD")) {
            ++detailedBackdrops;
            const QImage detail(":/classic/"+record.value("drawingHD").toString());
            const int scale=detail.width()/base.width();
            if (scale<2 || detail.height()!=scale*base.height()) return 47;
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
            expected.drawImage(QRect(QPoint(),logical),detail,QRect(0,y*scale,w*scale,(bottom-y)*scale));expected.end();
            if (actual!=reference) return 48;
        }
    }
    if (backdropHashes.size()!=21 || detailedBackdrops!=21 || backdropHashes.contains(empty)) return 6;
    // RGB checksums of each registered colour AVB icon drawn at 40x40,
    // ordered by the asset name.
    const std::array<unsigned,40> nativeIcons{0xf7660367,0xbfabfd50,0x6d731e88,0x281ebf40,0x183020ed,0x2bcf1205,0xed7d496f,0x90c553dc,0x85faa023,0x2c86e044,0x38bb9962,0x5fc195a8,0x4a10af60,0xc8975429,0x0ca5b487,0x78c64f97,0x07fbe8b1,0xb5953b91,0x8ebe15a8,0x81aa4ae7,0xd56a6088,0x253328e8,0x8d0e9ac9,0x68ea6b9a,0xdd7d7b86,0x423c423a,0x2523f704,0xa21986f9,0x9d0ae3f9,0x524a5acb,0x7c3c6d7a,0x13c8e785,0x59387fb2,0xf28420fc,0x6bf42600,0xf71c993b,0x091d0034,0x4bf15b9f,0x566e6ce5,0xa047e24a};
    int poses=0, remasteredHeads=0, staleIcons=0;
    for (int index=0;index<art.avatars.size();++index) {
        const auto& name=art.avatars.at(index);
        ArtActor last;
        QImage icon(40,40,QImage::Format_RGB32);
        icon.fill(Qt::magenta);
        QPainter painter(&icon);
        art.drawOriginalIcon(painter,name,icon.rect());
        painter.end();
        unsigned checksum=2166136261u;
        for (int y=0;y<icon.height();++y) for (int x=0;x<icon.width();++x)
            checksum=(checksum^(icon.pixel(x,y)&0xffffff))*16777619u;
        if (checksum!=nativeIcons[index]) { std::printf("icon %d 0x%08x\n",index,checksum); ++staleIcons; }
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
    const unsigned editionIcons[]{0x6d731e88,0x2bcf1205,0x90c553dc,0x46dc6b00};
    for (int i=0;i<editions.size();++i) {
        const auto& edition=editions[i];
        const auto* alternate=art.avatarPack(edition);
        const auto* base=art.avatarPack(edition.section('/',1));
        if (!alternate || !base || base==alternate || alternate->wireName!=base->wireName ||
            alternate->faces.size()+alternate->bodies.size()!=expectedRecords[i]) return 41;
        QImage icon(40,40,QImage::Format_RGB32); icon.fill(Qt::magenta);
        QPainter painter(&icon); art.drawOriginalIcon(painter,edition,icon.rect()); painter.end();
        unsigned checksum=2166136261u;
        for (int y=0;y<icon.height();++y) for (int x=0;x<icon.width();++x)
            checksum=(checksum^(icon.pixel(x,y)&0xffffff))*16777619u;
        if (checksum!=editionIcons[i]) { std::printf("edition %d 0x%08x\n",i,checksum); return 42; }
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
    if (canvas.castNames(3)!=QStringList({"Zoe","Bolo","Anna"}) || !art.titles.contains(canvas.documentTitle())) return 26;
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
}

