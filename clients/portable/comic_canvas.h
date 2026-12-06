#pragma once
#include "classic_art.h"
#include "classic_text.h"
#include "comic_data.h"
#include <QDesktopServices>
#include <QClipboard>
#include <QGuiApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPageRanges>
#include <QUrl>
#include "ircv3.h"
#include "woodring.h"
#include "../windows/panel_order.h"
#include <QTextLayout>
#include <QTextBoundaryFinder>
#include <QTimer>
#include <QDateTime>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPagedPaintDevice>
#include <QRandomGenerator>
#include <QLocale>
#include <QResizeEvent>
#include <QPaintEvent>
#include <QSet>
#include <QWidget>
#include <functional>

struct ComicMessage {
    QString who;
    QString text;
    QString mood;
    ArtActor actor;
    QDateTime timestamp;
    int speaker{};
    std::optional<classic_wire::Display> display;
    QString announcedAvatar;
    classic_wire::Mode mode{classic_wire::Mode::say};
    bool reaction{};
    comic_text::Formats formats;
    bool parsed{};
    QString msgid;

};

class ComicCanvas final : public QWidget {
public:
    // Observers for the plain-text view. They see network messages, history
    // pages and redactions, never the window's own synthetic status lines.
    std::function<void(const ComicMessage&)> appended;
    std::function<void(const QVector<ComicMessage>&)> prepended;
    std::function<void(const QString&)> redacted;
    std::function<void(const ComicMessage&)> edited;
    explicit ComicCanvas(QWidget *parent = nullptr) : QWidget(parent) {
        setObjectName("transcriptCanvas");
        if (parent) parent->installEventFilter(this);
        setMinimumWidth(190);
        setMouseTracking(true);
        setBackgroundRole(QPalette::Base);
        setAutoFillBackground(true);
        if (art.ready()) setFont(art.comicFont);
        messages = {
            {"Bolo", "Has anyone found the old lighthouse?", {}, {}},
            {"Buck", "Past the cliffs. Follow the gulls!", {}, {}},
            {"Bolo", "I see it! The view is incredible.", {}, {}}
        };
        pickTitle();
        rebuildCast();
    }
    void beginChannel(const QString& localNick={}) {
        messages.clear();
        messageIds.clear();
        announced.clear();
        pendingDisplay.clear();
        roster.clear();
        names.clear();
        departed.clear();
        self=localNick.toCaseFolded();
        localAvatar.clear();
        // A room's backdrop stays with the room.
        if (backdrop != ownBackdrop) { backdrop = ownBackdrop; update(); }
        pickTitle();
        if (!localNick.isEmpty()) joinUser(localNick);
        rebuildCast();
        if (castChanged) castChanged();
    }
    void joinUser(const QString& who) {
        if (who.isEmpty()) return;
        const auto key=who.toCaseFolded();
        if (!names.contains(key)) roster.append(key);
        names.insert(key,who);
        if (art.ready() && !cast.contains(key))
            cast.insert(key,art.avatars.contains(key)?key:art.avatars[cast.size()%art.avatars.size()]);
        departed.remove(key);
        update(titleRect());
        if (castChanged) castChanged();
    }
    void addMessage(const QString &who, const QString &text, const QDateTime &timestamp = {}, const QString &id = {}) {
        if (!id.isEmpty()) {
            if (messageIds.contains(id)) return;
            messageIds.insert(id);
        }
        messages.push_back({who, text, {}, {},
                            timestamp.isValid() ? timestamp : QDateTime::currentDateTime()});
        messages.back().msgid=id;
        assign(messages.back());
        reflow(true);
    }
    void forgetUser(const QString& who) {
        const auto key=who.toCaseFolded();
        if (art.avatars.contains(announced.value(key))) cast[key]=announced.value(key);
        announced.remove(key);
        pendingDisplay.remove(key);
        departed.insert(key);
        update(titleRect());
        if (castChanged) castChanged();
    }
    void renameUser(const QString& oldName,const QString& newName) {
        const auto from=oldName.toCaseFolded(),to=newName.toCaseFolded();
        if (!names.contains(from) || newName.isEmpty()) return;
        if (from!=to) {
            roster.replace(roster.indexOf(from),to);
            names.remove(from);
            cast[to]=cast.take(from);
            if (announced.contains(from)) announced[to]=announced.take(from);
            if (pendingDisplay.contains(from)) pendingDisplay[to]=pendingDisplay.take(from);
            if (last.contains(from)) last[to]=last.take(from);
            if (speakerIds.contains(from)) speakerIds[to]=speakerIds.take(from);
            sends[to]=sends.take(from);
            if (self==from) self=to;
        }
        names[to]=newName;
        update(titleRect());
        if (castChanged) castChanged();
    }
    void displayData(const QString& who,std::string_view wire) {
        if (avatarAnnouncement(who,wire)) return;
        const auto display=classic_wire::display(wire);
        const QString key=who.toCaseFolded();
        if (display && (pendingDisplay.contains(key) || pendingDisplay.size()<256)) pendingDisplay.insert(key,*display);
        else pendingDisplay.remove(key);
    }
    void selectLocalAvatar(const QString& avatar) {
        localAvatar=avatar;
        update(titleRect());
        if (castChanged) castChanged();
    }
    void addWireMessage(const QString& who,std::string_view wire,const QDateTime& time={},const QString& id={},const QString& poseEdition={}) {
        if (!id.isEmpty() && messageIds.contains(id)) return;
        if (avatarAnnouncement(who,wire)) return;
        // A room backdrop change is data, never a panel (history included).
        if (comic_data::is_backdrop(wire)) return;
        auto message=decode(who,wire,time);
        if (!message) return;
        if (who.toCaseFolded()==self) {
            const auto& choice=poseEdition.isEmpty()?localAvatar:poseEdition;
            const auto* pack=art.avatarPack(choice);
            if (pack && (pack->wireName==message->announcedAvatar || !poseEdition.isEmpty()))
                message->announcedAvatar=choice;
        }
        if (!id.isEmpty()) messageIds.insert(id);
        message->msgid=id;
        messages.push_back(std::move(*message));
        assign(messages.back());
        reflow(true);
        if (appended) appended(messages.back());
    }
    const ComicMessage& messageAt(qsizetype index) const {return messages.at(index);}
    void redactMessage(const QString& id) {
        if (messages.removeIf([&](const ComicMessage& m){return m.msgid==id;})) rebuildCast();
        if (redacted) redacted(id);
    }
    // Replaces the words of a message its author edited. The pose stays, and a
    // pose-only line or a message from someone else is left alone.
    bool editMessage(const QString& id,const QString& who,std::string_view wire) {
        if (id.isEmpty()) return false;
        const auto found=std::find_if(messages.begin(),messages.end(),[&](const ComicMessage& m){return m.msgid==id;});
        if (found==messages.end() || found->reaction || found->who.compare(who,Qt::CaseInsensitive)!=0) return false;
        if (wire.starts_with("(#")) {
            const auto end=wire.find(") ");
            if (end!=wire.npos && classic_wire::display(wire.substr(1,end-1))) wire.remove_prefix(end+2);
        }
        bool action=false;
        if (wire.starts_with(char(1)) && wire.ends_with(char(1))) {
            constexpr std::string_view prefix="\001ACTION ";
            if (!wire.starts_with(prefix)) return false;
            wire.remove_prefix(prefix.size()); wire.remove_suffix(1);
            action=true;
        }
        QString text=QString::fromUtf8(wire.data(),qsizetype(wire.size()));
        if (text.isEmpty() || text=="<Chr>") return false;
        if (action) text=found->who+" "+text;
        found->formats=comic_text::parse(text);
        found->text=text;
        found->parsed=true;
        if (action) found->mode=classic_wire::Mode::action;
        else if (found->mode==classic_wire::Mode::action) found->mode=classic_wire::Mode::say;
        reflow();
        if (edited) edited(*found);
        return true;
    }
    void prependHistory(const std::vector<ircv3::HistoryEntry> &entries) {
        QVector<ComicMessage> page;
        // History batches carry their own chronological stream of announcements.
        auto liveAvatars=std::move(announced);
        auto liveDisplay=std::move(pendingDisplay);
        announced.clear();
        pendingDisplay.clear();
        for (const auto &entry : entries) {
            const QString who=QString::fromStdString(entry.sender);
            if (avatarAnnouncement(who,entry.text)) continue;
            if (comic_data::is_backdrop(entry.text)) continue;  // data, never a panel
            const QString id = QString::fromStdString(entry.msgid);
            if (!id.isEmpty()) {
                if (messageIds.contains(id)) continue;
                messageIds.insert(id);
            }
            const auto recordedTime=QDateTime::fromString(QString::fromStdString(entry.time),Qt::ISODateWithMs);
            auto item=decode(who,entry.text,recordedTime);
            if (item) {item->timestamp=recordedTime;item->msgid=id;page.push_back(std::move(*item));}
        }
        announced=std::move(liveAvatars);
        pendingDisplay=std::move(liveDisplay);
        if (page.isEmpty()) return;
        const auto added=page.size();
        page += messages;
        messages.swap(page);
        rebuildCast();
        if (prepended) prepended(messages.mid(0,added));
    }
    qsizetype messageCount() const { return messages.size(); }
    const QString& poseAt(qsizetype index) const { return messages.at(index).mood; }
    const ClassicArt& artwork() const { return art; }
    // Called when someone arrives, leaves or is renamed.
    std::function<void()> castChanged;
    // The people in the room, in the order they arrived.
    QStringList members() const {
        QStringList out;
        for (const auto& key:roster)
            if (!departed.contains(key)) out << names.value(key,key);
        return out;
    }
    // The character a nickname is drawn as.
    QString avatarOf(const QString& nick) const { return starAvatar(nick.toCaseFolded()); }
    QString localAvatarName() const {
        const QString chosen=self.isEmpty() ? localAvatar : starAvatar(self);
        return art.avatarPack(chosen) ? chosen : (art.avatars.isEmpty() ? QString{} : art.avatars.front());
    }
    void drawMemberIcon(QPainter& painter,const QString& nick,QRectF bounds) { art.drawIcon(painter,avatarOf(nick),bounds); }
    // The local character, full length, wearing the expression picked on the
    // emotion wheel (or its neutral pose).
    void drawCharacter(QPainter& painter,QRect bounds,const QString& avatar,int emotion) {
        if (!art.ready() || bounds.isEmpty()) return;
        std::vector<ClassicExpression> wanted;
        if (emotion>=0) wanted.push_back({static_cast<comic_pose::Emotion>(emotion),1});
        const auto actor=art.select(avatar,wanted);
        const auto body=actor.dimensions();
        if (body.width<=0 || body.height<=0) return;
        const qreal scale=std::min(bounds.width()/qreal(body.width),bounds.height()/qreal(body.height));
        const int w=qRound(body.width*scale),h=qRound(body.height*scale);
        const int x=bounds.x()+(bounds.width()-w)/2,y=bounds.bottom()-h;
        art.drawActor(painter,actor,{x,y,x+w,y+h});
    }
    // Speech balloons: 0 classic, 1 rounded, 2 square, 3 soft.
    int bubbleStyle() const { return bubbles; }
    void setBubbleStyle(int style) { bubbles=std::clamp(style,0,3); update(); }
    // Panels per row: 0 picks as many as fit (the original rule, with the
    // smallest panel set by panelSize), or a fixed count from 1 to 8.
    int panelColumns() const { return fixedColumns; }
    void setPanelColumns(int columns) { fixedColumns=std::clamp(columns,0,8); reflow(); }
    // Smallest automatic panel: 0 small, 1 classic, 2 large.
    int panelSize() const { return autoPanelSize; }
    void setPanelSize(int size) { autoPanelSize=std::clamp(size,0,2); reflow(); }
    // Lay the page out again for the current size; a hidden canvas (the
    // native interfaces' off-screen engine) gets no resize events.
    void relayout() { reflow(); }
    // Columns the current width gives.
    int columnsInUse() const { return columnsNow; }
    const QStringList& backdrops() const { return art.backdrops; }
    // Your own backdrop choice. False for a backdrop this art does not have.
    bool setBackdrop(const QString& name) {
        if (!art.backdrops.contains(name)) return false;
        ownBackdrop = name;
        if (backdrop != name) { backdrop = name; update(); }
        return true;
    }
    // The room's backdrop, set by an operator: shown until you choose your
    // own or the room changes. False for a backdrop this art does not have.
    bool setRoomBackdrop(const QString& name) {
        if (!art.backdrops.contains(name)) return false;
        if (backdrop != name) { backdrop = name; update(); }
        return true;
    }
    // Back to your own backdrop, as on leaving a room.
    void clearRoomBackdrop() { if (backdrop != ownBackdrop) { backdrop = ownBackdrop; update(); } }
    const QString& currentBackdrop() const { return backdrop; }
    int panelCount() const { return panels.size(); }
    QRect titleRect() const {return {18,18,cellSize,cellSize};}
    const QString& documentTitle() const {return title;}
    void setComicFont(const QFont& chosen) {
        setFont(chosen);
        reflow();
    }
    QStringList castNames(int limit) const {
        QStringList stars;
        for (const auto& key:roster) {
            const auto* pack=art.avatarPack(starAvatar(key));
            if (!pack || pack->icon.isEmpty()) continue;
            const int at=classic_panel::starInsertion(key==self,int(stars.size()),limit,[&](int i) {
                const auto& other=stars.at(i);
                return classic_panel::outranksStar(departed.contains(key),sends.value(key),
                                                   departed.contains(other),sends.value(other));
            });
            if (at>=0) stars.insert(at,key);
            if (stars.size()>limit) stars.removeLast();
        }
        for (auto& key:stars) key=names.value(key);
        return stars;
    }
    // The printer draws the same cells as the viewport. Rasterize each cell
    // separately because PDF/printer engines do not implement GDI bitmap ops.
    int printDocument(QPagedPaintDevice& device,const QPageRanges& selected={},bool reverse=false) {
        const int dpi=device.logicalDpiX();
        const int width=qRound(device.width()*1440./dpi);
        const int height=qRound(device.height()*1440./device.logicalDpiY());
        const int side=cellSize*twips;
        if (side<=0 || height<=375) return 0;
        const auto grid=classic_panel::printGrid(width,height-375,side,side,144,144);
        const int pages=grid.pageCount(1+int(panels.size()));
        if (!pages || (!selected.isEmpty() && selected.firstPage()>pages)) return 0;
        QPainter printer;
        if (!printer.begin(&device)) return 0;
        const auto now=QDateTime::currentDateTime();
        int printed=0;
        for (int step=0;step<pages;++step) {
            const int page=reverse ? pages-1-step : step;
            if (!selected.isEmpty() && !selected.contains(page+1)) continue;
            if (printed && !device.newPage()) return 0;
            ++printed;
            printer.save();
            printer.scale(dpi/1440.,device.logicalDpiY()/1440.);
            for (int i=0;i<grid.rows*grid.columns;++i) {
                const int index=page*grid.rows*grid.columns+i;
                if (index>panels.size()) break;
                const int pixels=qBound(1,qRound(side*std::min(300,dpi)/1440.),2048);
                QImage tile(pixels,pixels,QImage::Format_RGB32);
                tile.fill(Qt::white);
                QPainter raster(&tile);
                raster.scale(qreal(pixels)/cellSize,qreal(pixels)/cellSize);
                if (index) drawPanel(raster,panels[index-1],{cellSize,cellSize});
                else drawTitle(raster);
                raster.end();
                printer.drawImage(QRect(grid.left+(i%grid.columns)*(side+144),grid.top+(i/grid.columns)*(side+144),side,side),tile);
            }
            QFont footer=font();
            footer.setWeight(QFont::Normal);
            footer.setPixelSize(250);
            printer.setFont(footer);
            const QRect band(1000,height-375,width-2000,375);
            const QString number=tr("Page %1").arg(page+1);
            const QString stamp=QLocale().toString(now.time(),QLocale::ShortFormat)
                              +"   "+QLocale().toString(now.date(),QLocale::ShortFormat);
            const QFontMetricsF footerMetrics(footer,&device);
            const qreal span=2*std::max(footerMetrics.horizontalAdvance("Comic Chat"),footerMetrics.horizontalAdvance(stamp))
                            +footerMetrics.horizontalAdvance(number)+160;
            if (span>band.width()) {
                footer.setPixelSize(std::max(1,int(250*band.width()/span)));
                printer.setFont(footer);
            }
            printer.drawText(band,Qt::AlignLeft|Qt::AlignBottom,"Comic Chat");
            printer.drawText(band,Qt::AlignHCenter|Qt::AlignBottom,number);
            printer.drawText(band,Qt::AlignRight|Qt::AlignBottom,stamp);
            printer.restore();
        }
        return printer.end()?printed:0;
    }
    QRect panelRect(int i) const {const auto& p=panels.at(i);return {p.x,p.y,p.height,p.height};}
    int panelActorCount(int i) const {return int(panels.at(i).actors.size());}
    int panelBalloonCount(int i) const {return int(panels.at(i).captions.size());}
    const QString& segmentText(int i) const {return segments.at(i).text;}
    const comic_text::Formats& segmentFormats(int i) const {return segments.at(i).formats;}
    int segmentCount() const {return int(segments.size());}
    QString linkAt(QPointF pos) const {
        for (const auto& panel:panels) {
            const QPointF local=pos-QPointF(panel.x,panel.y);
            if (!QRectF(0,0,panel.height,panel.height).contains(local)) continue;
            for (const auto& cap:panel.captions) {
                const qreal baseline=-qreal(cap.origin.y)/twips+fontMetrics().ascent();
                for (int i=0;i<cap.lines.size();++i) {
                    const auto& layout=*cap.lines[i].layout;
                    const auto row=layout.lineAt(0);
                    const qreal x=qreal(cap.origin.x+cap.widths[i+1].left)/twips;
                    const qreal y=baseline+(i+1)*fontMetrics().height()-row.ascent();
                    if (!QRectF(x,y,row.naturalTextWidth(),row.height()).contains(local)) continue;
                    const int cursor=row.xToCursor(local.x()-x,QTextLine::CursorOnCharacter);
                    for (const auto& run:layout.formats()) {
                        if (cursor>=run.start && cursor<run.start+run.length) return run.format.anchorHref();
                    }
                }
            }
            break;
        }
        return {};
    }

protected:
    void mouseMoveEvent(QMouseEvent* event) override {
        if (linkAt(event->position()).isEmpty()) unsetCursor();
        else setCursor(Qt::PointingHandCursor);
        QWidget::mouseMoveEvent(event);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button()==Qt::LeftButton) pressedLink=linkAt(event->position());
        QWidget::mousePressEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button()==Qt::LeftButton && !pressedLink.isEmpty() && pressedLink==linkAt(event->position())) {
            const QUrl target(pressedLink,QUrl::StrictMode);
            if (target.isValid() && (target.scheme()=="https" || target.scheme()=="http" ||
                                     target.scheme()=="mailto" || target.scheme()=="ftp"))
                QDesktopServices::openUrl(target);
        }
        pressedLink.clear();
        QWidget::mouseReleaseEvent(event);
    }
    void contextMenuEvent(QContextMenuEvent* event) override {
        const auto link=linkAt(event->pos());
        if (link.isEmpty()) {QWidget::contextMenuEvent(event);return;}
        QMenu menu(this);
        auto* copy=menu.addAction(tr("Copy link address"));
        if (menu.exec(event->globalPos())==copy && linkAt(event->pos())==link)
            QGuiApplication::clipboard()->setText(link);
    }
    bool event(QEvent* e) override {
        if (e->type()==QEvent::ParentAboutToChange && parentWidget()) parentWidget()->removeEventFilter(this);
        const bool handled=QWidget::event(e);
        if (e->type()==QEvent::ParentChange && parentWidget()) parentWidget()->installEventFilter(this);
        return handled;
    }
    bool eventFilter(QObject* watched,QEvent* e) override {
        // A long canvas can keep the same dimensions while its scroll
        // viewport becomes shorter. The original page uses both dimensions.
        if (watched==parentWidget() && e->type()==QEvent::Resize && !viewportResizeQueued) {
            viewportResizeQueued=true;
            QTimer::singleShot(0,this,[this] {
                viewportResizeQueued=false;
                if (parentWidget() && std::max(154,parentWidget()->height())!=layoutViewportHeight) reflow();
            });
        }
        return QWidget::eventFilter(watched,e);
    }
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        if (event->size().width() != event->oldSize().width()) reflow();
    }
    QSize sizeHint() const override { return {720,contentHeight}; }
    void paintEvent(QPaintEvent* event) override {
        QPainter painter(this);
        painter.fillRect(event->rect(), palette().color(QPalette::Base));
        if (!art.ready()) {
            painter.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, "The Comic Chat artwork bundle could not be opened.");
            return;
        }
        if (titleRect().intersects(event->rect())) {
            painter.save();
            painter.translate(titleRect().topLeft());
            drawTitle(painter);
            painter.restore();
        }
        for (const auto& panel : panels) {
            const QRect bounds(panel.x,panel.y,panel.height,panel.height);
            const QRect visible = bounds.intersected(event->rect());
            if (visible.isEmpty()) continue;
            const qreal dpr = devicePixelRatioF();
            QImage image((visible.size() * dpr).expandedTo(QSize(1,1)),QImage::Format_RGB32);
            image.setDevicePixelRatio(dpr);
            image.fill(Qt::white);
            QPainter raster(&image);
            raster.translate(bounds.topLeft()-visible.topLeft());
            drawPanel(raster,panel,bounds.size());
            raster.end();
            painter.drawImage(visible.topLeft(),image);
        }
    }

private:
    struct Caption {
        QString heading;
        QVector<comic_text::Line> lines;
        std::vector<woodring::Line> widths;
        QPainterPath outline, dashed;
        QVector<QRectF> bubbles;
        int actor{};
        classic_wire::Mode mode{classic_wire::Mode::say};
        woodring::Point origin{};
        classic_panel::Rect cloud{};
        classic_panel::Span route{};
        int arrow{}, labelBottom{};
    };
    struct Panel {
        int first{}, count{}, x{}, y{}, height{};
        QVector<int> actors;
        QVector<Caption> captions;
        std::vector<classic_panel::Speaker> speakers;
        std::vector<int> order;
    };
    static constexpr int twips = 15; // 1440 TWIPS / 96 Qt logical pixels per inch.

    Caption measure(const ComicMessage& message, int col) const {
        Caption caption;
        QFont headingFont = font();
        headingFont.setBold(true);
        const QFontMetrics headings(headingFont);
        QString heading = message.who;
        if (message.timestamp.isValid()) heading += "  " + message.timestamp.toLocalTime().toString("HH:mm");
        caption.heading = headings.elidedText(heading, Qt::ElideRight, col);
        auto appendWidth = [&](int width) {
            const int clipped = std::min(width, col) * twips;
            caption.widths.push_back({(col * twips - clipped) / 2, clipped});
        };
        appendWidth(headings.horizontalAdvance(caption.heading));
        int start=0;
        do {
            const auto row=comic_text::nextLine(message.text,message.formats,font(),start,col);
            appendWidth(qCeil(row.width()));
            caption.lines.append(row);
            start=comic_text::following(message.text,start+row.length);
        } while (start<message.text.size());
        int widest = 0;
        for (const auto& line : caption.widths) widest = std::max(widest,line.width);
        for (auto& line : caption.widths) line.left=message.mode==classic_wire::Mode::action ? 0 : (widest-line.width)/2;
        return caption;
    }
    QHash<QString,QString> announced;
    QString title,self;
    QString pressedLink;
    QStringList roster;
    QHash<QString,QString> names;
    QHash<QString,int> sends;
    QSet<QString> departed;
    int cellSize{240};
    void pickTitle() {
        if (!art.titles.isEmpty()) title=art.titles.at(QRandomGenerator::global()->bounded(int(art.titles.size())));
    }
    QString localAvatar;
    int bubbles{0};
    int fixedColumns{0}, autoPanelSize{1}, columnsNow{1};
    QString starAvatar(const QString& key) const {
        if (key==self && !localAvatar.isEmpty()) return localAvatar;
        const QString choice=announced.value(key);
        if (art.avatars.contains(choice)) return choice;
        return cast.value(key);
    }
    void drawTitle(QPainter& p) {
        p.save();
        p.setClipRect(0,0,cellSize,cellSize);
        p.fillRect(0,0,cellSize,cellSize,Qt::white);
        p.setPen(Qt::black);
        const int side=cellSize*twips;
        QFont titleFont=font(), shout=font();
        const int balloon=font().pixelSize()>0 ? -font().pixelSize()*twips : -qRound(font().pointSizeF()*20);
        titleFont.setPixelSize(std::max(1,qRound(-classic_panel::titleFontHeight(side,-576,balloon,true)/qreal(twips))));
        shout.setPixelSize(std::max(1,qRound(-classic_panel::titleFontHeight(side,-252,balloon,false)/qreal(twips))));
        p.setFont(titleFont);
        const int flags=Qt::AlignTop|Qt::AlignHCenter|Qt::TextWordWrap;
        const QRect titleBox(0,100/twips,cellSize,cellSize/2);
        const auto measured=QFontMetrics(titleFont).boundingRect(titleBox,flags,title);
        p.drawText(titleBox,flags,title);
        p.setFont(shout);
        const QFontMetrics metrics(shout);
        const int y=measured.y()+measured.height();
        p.drawText(QRect(0,y,cellSize,metrics.height()),Qt::AlignHCenter|Qt::AlignTop,art.starring);
        const auto rows=classic_panel::castRows(side,(y+metrics.height())*twips,metrics.height()*twips);
        const auto stars=castNames(std::max(0,rows.capacity));
        int longest=0;
        for (const auto& nick:stars) longest=std::max(longest,metrics.horizontalAdvance(nick)*twips);
        const int left=classic_panel::castLeft(side,longest);
        int top=rows.firstTop;
        for (const auto& nick:stars) {
            art.drawIcon(p,starAvatar(nick.toCaseFolded()),QRectF(left/qreal(twips),(top+(rows.height-500)/2)/qreal(twips),500./twips,500./twips));
            const int textLeft=(left+600)/twips;
            const QRect textBox(textLeft,top/twips,cellSize-textLeft,rows.height/twips);
            p.drawText(textBox,Qt::AlignLeft|Qt::AlignVCenter,metrics.elidedText(nick,Qt::ElideRight,textBox.width()));
            top+=rows.height;
        }
        p.restore();
    }
    QHash<QString,classic_wire::Display> pendingDisplay;
    bool avatarAnnouncement(const QString& who,std::string_view wire) {
        constexpr std::string_view prefix="# Appears as ";
        if (!wire.starts_with(prefix)) return false;
        const auto name=wire.substr(prefix.size(),wire.find_first_of(".,) ",prefix.size())-prefix.size());
        // The original announcement may append a remote art URL. Use only a
        // registered local avatar here; unknown avatars use emotion remapping.
        if (!name.empty() && name.size()<=256 && (announced.contains(who.toCaseFolded()) || announced.size()<4096)) {
            const auto canonical=QString::fromUtf8(name.data(),qsizetype(name.size())).toCaseFolded();
            // A peer announces an AVB basename. Edition-qualified IDs are local.
            announced[who.toCaseFolded()]=art.alternateAvatars.contains(canonical)?QString{}:canonical;
            update(titleRect());
        }
        return true;
    }
    std::optional<ComicMessage> decode(const QString& who,std::string_view wire,const QDateTime& time) {
        ComicMessage out;
        out.who=who;
        out.timestamp=time.isValid()?time:QDateTime::currentDateTime();
        const auto key=who.toCaseFolded();
        out.announcedAvatar=announced.value(key);
        auto pending=pendingDisplay.find(key);
        if (pending!=pendingDisplay.end()) {out.display=pending.value(); pendingDisplay.erase(pending);}
        if (wire.starts_with("(#")) {
            const auto end=wire.find(") ");
            if (end!=wire.npos) if (auto parsed=classic_wire::display(wire.substr(1,end-1))) {
                out.display=std::move(parsed); wire.remove_prefix(end+2);
            }
        }
        if (out.display) out.mode=out.display->mode;
        if (wire.starts_with(char(1)) && wire.ends_with(char(1))) {
            constexpr std::string_view prefix="\001ACTION ";
            if (!wire.starts_with(prefix)) return {};
            wire.remove_prefix(prefix.size()); wire.remove_suffix(1);
            out.mode=classic_wire::Mode::action;
        }
        out.text=QString::fromUtf8(wire.data(),qsizetype(wire.size()));
        if (out.mode==classic_wire::Mode::action) out.text=who+" "+out.text;
        out.reaction=out.text=="<Chr>";
        return out;
    }
    ClassicArt art;
    QString backdrop{"room"}, ownBackdrop{"room"};
    QVector<ComicMessage> messages;
    QVector<Panel> panels;
    QVector<ComicMessage> segments; // drawable pieces of transcript entries, including continuations
    int layoutViewportHeight{540};
    bool viewportResizeQueued{};
    QSet<QString> messageIds;
    QHash<QString,QString> cast;
    QHash<QString,ArtActor> last;
    QHash<QString,int> speakerIds;
    QHash<int,classic_panel::Neighbors> neighbors;
    int contentHeight{36};

    void assign(ComicMessage& message) {
        if (!message.parsed) {
            message.formats=comic_text::parse(message.text);
            message.parsed=true;
        }
        const QString nick = message.who.toCaseFolded();
        if (!names.contains(nick)) joinUser(message.who);
        ++sends[nick];
        if (!speakerIds.contains(nick)) speakerIds.insert(nick,speakerIds.size()+1);
        message.speaker=speakerIds[nick];
        const auto candidates = classicExpressions(message.text.toUtf8().toStdString());
        message.mood = candidates.empty() ? "neutral" :
            comic_pose::names[static_cast<unsigned>(candidates.front().emotion)];
        if (!art.ready()) return;
        if (!cast.contains(nick))
            cast.insert(nick,art.avatars.contains(nick) ? nick : art.avatars[cast.size() % art.avatars.size()]);
        const bool known=art.avatars.contains(message.announcedAvatar) || art.alternateAvatars.contains(message.announcedAvatar);
        const QString avatar=known?message.announcedAvatar:cast[nick];
        message.actor=message.display ? art.directed(avatar,*message.display,known,last.value(nick))
                                      : art.select(avatar,candidates,last.value(nick));
        last.insert(nick,message.actor);
    }
    void rebuildCast() {
        cast.clear();
        sends.clear();
        for (const auto& key:roster)
            if (art.ready()) cast.insert(key,art.avatars.contains(key)?key:art.avatars[cast.size()%art.avatars.size()]);
        speakerIds.clear();
        last.clear();
        for (auto& message : messages) assign(message);
        reflow();
    }
    // Qt supplies measured Unicode runs. Placement, route clearance, contour
    // registration and docking use the original upward-positive TWIPS.
    bool fit(Panel& panel, int w, bool force) {
        const int lineHeight=fontMetrics().height()*twips;
        QVector<Caption> captions;
        std::vector<classic_panel::Speaker> speakers;
        QVector<int> actors;
        QVector<int> speakerForLine;
        for (int i=panel.first;i<panel.first+panel.count;++i) {
            const auto& message=segments[i];
            const int id=message.speaker;
            auto found=std::find_if(speakers.begin(),speakers.end(),[&](const auto& item){return item.avatar==id;});
            int index=static_cast<int>(found-speakers.begin());
            if (found==speakers.end()) {
                speakers.push_back({id,std::uintptr_t(id),neighbors.value(id)});
                actors.push_back(i);
            } else actors[index]=i; // AddReaction replaces this actor's previous pose.
            if (message.display && !message.display->addressees.empty()) {
                auto& addressees=speakers[index].addressees;
                addressees.clear();
                for (const auto& name:QString::fromStdString(message.display->addressees).split(',',Qt::SkipEmptyParts)) {
                    const int target=speakerIds.value(name.trimmed().toCaseFolded());
                    if (target) addressees.push_back(std::uintptr_t(target));
                }
            }
            speakerForLine.push_back(index);
        }
        panel.actors=actors;
        const auto order=classic_panel::orderSpeakers(speakers);
        const auto bodies=placedBodies(panel,{w,panel.height},speakers,order).first;
        const int panelWidth=w*twips, panelHeight=panel.height*twips;
        const classic_panel::Rect free{60,-60,panelWidth-60,-panelHeight/2};
        // VC's original rand() sequence, kept local so redraws are repeatable.
        unsigned seed=static_cast<unsigned>(panel.first+1);
        auto random=[&] {
            seed=214013u*seed+2531011u;
            return double((seed>>16)&32767u)/32767.0;
        };
        for (int n=0; n<panel.count; ++n) {
            const auto& message=segments[panel.first+n];
            if (message.reaction) continue;
            const int actor=speakerForLine[n];
            const bool box=message.mode==classic_wire::Mode::action;
            const QString speech=message.text.toUpper();
            const int arrow=bodies[actor].arrow*twips;
            const int speechWidth=message.formats.isEmpty()?fontMetrics().horizontalAdvance(speech):
                qCeil(comic_text::shape(message.text,message.formats,font())->lineAt(0).horizontalAdvance());
            const int length=std::max(speechWidth,
                                      fontMetrics().horizontalAdvance(message.who+"  00:00"))*twips;
            const int area=int(std::min(2147483647., 1.3*length*(2.*lineHeight)));
            auto estimate=classic_panel::estimateCloud(free,length,area,box ? 0 : arrow,box,
                [&] {
                    int low=free.top;
                    for (const auto& c : captions) low=std::min(low,c.labelBottom);
                    return low;
                },
                [&] {
                    int widest=0;
                    for (const auto& word : speech.split(' ',Qt::SkipEmptyParts))
                        widest=std::max(widest,fontMetrics().horizontalAdvance(word)*twips);
                    return widest;
                },random);
            if (force) estimate={free.left,free.right};
            const auto space=classic_panel::interveningBox(free,estimate,int(captions.size()),
                [&](int i) { return captions[i].mode==classic_wire::Mode::action ? classic_panel::Span{-100000000,100000000} : classic_panel::routeAllowance(captions[i].arrow,captions[i].route,arrow); },
                [&](int i) { return captions[i].cloud; });
            if (space.right-space.left <= 200) return false;
            auto caption=measure(message,std::max(1,(space.right-space.left-200)/twips));
            const auto cloud=woodring::bounds(caption.widths,lineHeight,0,50,message.mode);
            caption.mode=message.mode;
            caption.actor=actor;
            auto& origin=caption.origin;
            origin={space.left-cloud.left,space.top-cloud.top};
            if (origin.y > -250) origin.y=free.top-20;
            caption.labelBottom=origin.y+cloud.bottom-cloud.top;
            caption.cloud={origin.x+cloud.left,origin.y+cloud.top,origin.x+cloud.right,origin.y+cloud.bottom};
            if (caption.cloud.bottom < free.bottom+100 && !force) return false;
            caption.route={caption.cloud.left,caption.cloud.right};
            caption.arrow=arrow;
            for (auto& previous : captions)
                if (previous.mode!=classic_wire::Mode::action) previous.route=classic_panel::excludeRoute(previous.arrow,previous.route,arrow,caption.route);
            captions.push_back(std::move(caption));
        }
        for (int n=0; n<captions.size(); ++n) {
            auto& caption=captions[n];
            const woodring::Layout layout{lineHeight,0,50,-int(caption.widths.size())*lineHeight,
                caption.route.left,caption.route.right,caption.origin,{caption.arrow,bodies[caption.actor].top*twips}};
            std::vector<woodring::DashPoint> dashes;
            const auto points=woodring::path(caption.widths,layout,caption.mode,&dashes);
            if (caption.mode==classic_wire::Mode::think)
                for (auto b:woodring::thoughtTail(layout))
                    caption.bubbles.push_back({qreal(b.left)/twips,-qreal(b.top)/twips,
                        qreal(b.right-b.left)/twips,qreal(b.top-b.bottom)/twips});
            auto toQt=[&](woodring::Point pt) {
                return QPointF(qreal(caption.origin.x+pt.x)/twips,-qreal(caption.origin.y+pt.y)/twips);
            };
            for (auto dash:dashes) {
                if (dash.ink) caption.dashed.lineTo(toQt(dash.at));
                else caption.dashed.moveTo(toQt(dash.at));
            }
            if (!points.empty()) caption.outline.moveTo(toQt(points.front()));
            for (size_t j=1; j+2<points.size(); j+=3)
                caption.outline.cubicTo(toQt(points[j]),toQt(points[j+1]),toQt(points[j+2]));
            caption.outline.closeSubpath();
        }
        panel.speakers=std::move(speakers);
        panel.order=order;
        panel.captions=std::move(captions);
        return true;
    }
    void rememberPanel(const Panel& panel) {
        for (int i=0; i<int(panel.speakers.size()); ++i) {
            const auto& speaker=panel.speakers[panel.order[i]];
            auto previous=speaker.last;
            previous.facingLeft=speaker.facingLeft;
            if (i>0) previous.right=panel.speakers[panel.order[i-1]].avatar;
            if (i+1<int(panel.speakers.size())) previous.left=panel.speakers[panel.order[i+1]].avatar;
            neighbors.insert(speaker.avatar,previous);
        }
    }
    int pageWidth(int columns) const {
        return classic_panel::pageCell(std::max(1,width()-36)*twips,
                                      layoutViewportHeight*twips,columns,144,144);
    }
    void appendSegments(const ComicMessage& input,int width) {
        // Original ForceFitBalloon / SplitHeight: reserve BORDERFUDGE and
        // space for the trailing ellipsis on the last permitted text line.
        ComicMessage part=input;
        const int col=std::max(1,width-22);
        const int maxLines=std::max(1,classic_panel::continuationLines(width*twips/2-60,fontMetrics().height()*twips)-1);
        while (!part.reaction && !part.text.isEmpty()) {
            int start=0,cut=0;
            for (int i=0;i<maxLines && start<part.text.size();++i) {
                auto row=comic_text::nextLine(part.text,part.formats,font(),start,col);
                cut=start+row.length;
                if (i==maxLines-1 && cut<part.text.size()) {
                    row=comic_text::nextLine(part.text,part.formats,font(),start,
                                             std::max(1,col-fontMetrics().horizontalAdvance("...")));
                    cut=start+row.length;
                }
                start=comic_text::following(part.text,cut);
            }
            if (start>=part.text.size()) break;
            // Make progress past a previous continuation prefix, preserving
            // whole Unicode graphemes when a very narrow font leaves no room.
            if (part.text.startsWith("...") && cut<=3) {
                QTextBoundaryFinder bounds(QTextBoundaryFinder::Grapheme,part.text);
                bounds.setPosition(3);
                cut=int(bounds.toNextBoundary());
            }
            if (cut<=0 || cut>=part.text.size()) break;
            auto first=part;
            first.text=part.text.left(cut);
            first.formats=comic_text::slice(part.formats,0,cut);
            first.text+="...";
            segments.push_back(std::move(first));
            cut=comic_text::following(part.text,cut);
            part.formats=comic_text::slice(part.formats,cut,int(part.text.size())-cut,3);
            part.text="..."+part.text.mid(cut);
        }
        segments.push_back(std::move(part));
    }
    void reflow(bool appended=false) {
        if (parentWidget()) layoutViewportHeight=std::max(154,parentWidget()->height());
        int columns=1;
        if (fixedColumns>0) {
            // Keep a fixed count readable: no panel narrower than 100 pixels.
            columns=fixedColumns;
            while (columns>1 && pageWidth(columns)/twips<100) --columns;
        } else {
            static constexpr int smallest[]={2000,3000,4200};
            for (int n=2;n<=(autoPanelSize==1?5:8) && pageWidth(n)>=smallest[autoPanelSize];++n) columns=n;
        }
        columnsNow=columns;
        const int w=std::max(fixedColumns>0?100:154,pageWidth(columns)/twips);
        cellSize=w;
        const int gap=classic_panel::rounded(144./twips);
        int start=0;
        if (appended && !panels.empty()) {
            start=panels.back().first;
            for (const auto& speaker:panels.back().speakers) neighbors.insert(speaker.avatar,speaker.last);
            panels.pop_back();
            appendSegments(messages.back(),w);
        } else {
            panels.clear(); neighbors.clear(); segments.clear();
            for (const auto& message:messages) appendSegments(message,w);
        }
        bool forceBreak=true;
        for (int i=start;i<segments.size();++i) {
            const auto& entry=segments[i];
            if (entry.text=="<Brk>") {forceBreak=true;continue;}
            bool fresh=forceBreak || panels.empty() || entry.mode==classic_wire::Mode::action;
            if (!fresh) {
                auto& panel=panels.back();
                if (entry.reaction) fresh=panel.speakers.size()>=5;
                else fresh=classic_panel::startsNewPanel(int(panel.captions.size()),int(panels.size())+1,[&]{
                    for (auto& speaker:panel.speakers) if (speaker.avatar==entry.speaker) return true;
                    return false;
                });
                if (!fresh) {
                    ++panel.count;
                    auto tentative=panel;
                    if (fit(tentative,w,false)) panel=std::move(tentative);
                    else {--panel.count;fresh=true;}
                }
            }
            if (fresh) {
                if (!panels.empty()) rememberPanel(panels.back());
                Panel panel;
                panel.first=i;panel.count=1;panel.height=w;
                const int index=int(panels.size())+1;
                panel.x=18+(index%columns)*(w+gap);
                panel.y=18+(index/columns)*(w+gap);
                if (!fit(panel,w,false)) fit(panel,w,true);
                panels.push_back(std::move(panel));
                forceBreak=false;
            }
        }
        if (!panels.empty()) rememberPanel(panels.back());
        contentHeight=(panels.empty()?18:panels.back().y)+w+18;
        setMinimumHeight(contentHeight);
        updateGeometry();
        update();
    }
    std::pair<std::vector<classic_panel::Body>,classic_panel::Camera> placedBodies(const Panel& panel, QSize extent,
            const std::vector<classic_panel::Speaker>& speakers, const std::vector<int>& order) const {
        std::vector<classic_panel::Body> placed;
        for (int index : order) {
            auto actor=segments[panel.actors[index]].actor.dimensions();
            if (speakers[index].facingLeft) actor.arrowPixel=actor.width-actor.arrowPixel;
            placed.push_back(actor);
        }
        const auto camera=classic_panel::layoutBodies(placed,extent.width(),extent.height(),[&] { return panel.first!=0; });
        std::vector<classic_panel::Body> bodies(placed.size());
        for (size_t i=0; i<order.size(); ++i) bodies[order[i]]=placed[i];
        return {std::move(bodies), camera};
    }
    static QColor mix(QColor a,QColor b,int percent) {
        auto blend=[percent](int x,int y){return x+(y-x)*percent/100;};
        return QColor(blend(a.red(),b.red()),blend(a.green(),b.green()),blend(a.blue(),b.blue()));
    }
    // A rounded or square balloon around the caption's lines, joined to a
    // tail that points where the classic balloon's tail would.
    QPainterPath shapedOutline(const Caption& caption,int speakerTop,bool rounded) const {
        int left=caption.widths.front().left,right=left+caption.widths.front().width;
        for (const auto& row:caption.widths) {
            left=std::min(left,row.left);
            right=std::max(right,row.left+row.width);
        }
        const qreal top=-qreal(caption.origin.y)/twips;
        const QRectF text(qreal(caption.origin.x+left)/twips,top,qreal(right-left)/twips,
                          qreal(caption.widths.size())*fontMetrics().height());
        const QRectF body=text.adjusted(-7,-4,7,4);
        const qreal radius=rounded ? std::min<qreal>(body.height()/2,fontMetrics().height()*0.9) : 0;
        QPainterPath shape;
        if (rounded) shape.addRoundedRect(body,radius,radius);
        else shape.addRect(body);
        if (caption.mode==classic_wire::Mode::think) return shape;
        const QPointF tip(qreal(caption.arrow)/twips,-qreal(speakerTop*twips+200)/twips);
        if (tip.y()<=body.bottom()+4) return shape;
        const qreal half=std::clamp(body.width()/8,4.0,9.0);
        const qreal attach=std::clamp(tip.x(),body.left()+radius+half,body.right()-radius-half);
        const qreal baseY=body.bottom()-std::min<qreal>(body.height()/2,4);
        QPainterPath tail;
        tail.moveTo(attach-half,baseY);
        if (rounded) {
            tail.quadTo(QPointF(attach-half/2,(baseY+tip.y())/2),tip);
            tail.quadTo(QPointF(attach+half/2,(baseY+tip.y())/2),QPointF(attach+half,baseY));
        } else {
            tail.lineTo(tip);
            tail.lineTo(attach+half,baseY);
        }
        tail.closeSubpath();
        return shape.united(tail);
    }
    void drawPanel(QPainter& painter, const Panel& panel, QSize extent) {
        const QRect frame(QPoint(0,0),extent);
        const auto [bodies, camera] = placedBodies(panel,extent,panel.speakers,panel.order);
        art.drawBackdrop(painter,backdrop,frame,camera);
        for (int n : panel.order) {
            const auto& b=bodies[n];
            art.drawActor(painter,segments[panel.actors[n]].actor,{b.x,-b.top,b.x+b.width,-b.top+b.height},panel.speakers[n].facingLeft);
        }

        painter.setRenderHint(QPainter::Antialiasing);
        const QColor accent=palette().color(QPalette::Highlight);
        const QColor softFill=mix(accent,Qt::white,86),softInk=mix(accent,Qt::black,45);
        for (int n=int(panel.captions.size())-1; n>=0; --n) {
            const auto& caption = panel.captions[n];
            const qreal x=qreal(caption.origin.x)/twips;
            const bool soft=bubbles==3;
            const bool shaped=(bubbles==1 || bubbles==2) && caption.mode!=classic_wire::Mode::action;
            const QColor ink=soft ? softInk : QColor(Qt::black);
            const QColor fill=soft ? softFill : QColor(Qt::white);
            painter.setPen(QPen(ink,1));
            painter.setBrush(fill);
            if (shaped) {
                QPen outline(ink,1.6);
                if (caption.mode==classic_wire::Mode::whisper) outline.setStyle(Qt::DashLine);
                painter.setPen(outline);
                painter.drawPath(shapedOutline(caption,bodies[caption.actor].top,bubbles==1));
            } else if (caption.mode==classic_wire::Mode::whisper) {
                painter.setPen(QPen(fill,100./twips));
                painter.drawPath(caption.outline);
                painter.setPen(QPen(ink,28./twips));
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(caption.dashed);
            } else painter.drawPath(caption.outline);
            painter.setPen(QPen(ink,1));
            painter.setBrush(fill);
            for (auto ellipse:caption.bubbles) painter.drawEllipse(ellipse);
            painter.setPen(Qt::black);
            QFont heading = font();
            heading.setBold(true);
            painter.setFont(heading);
            qreal baseline=-qreal(caption.origin.y)/twips+fontMetrics().ascent();
            painter.drawText(QPointF(x + qreal(caption.widths.front().left)/twips,baseline), caption.heading);
            painter.setFont(font());
            for (int j = 0; j < caption.lines.size(); ++j) {
                baseline += fontMetrics().height();
                const auto& row=caption.lines[j];
                row.layout->draw(&painter,QPointF(x+qreal(caption.widths[j+1].left)/twips,
                                                  baseline-row.layout->lineAt(0).ascent()));
            }
        }
        painter.setPen(QPen(Qt::black,2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(frame.adjusted(1,1,-1,-1));
    }
};
