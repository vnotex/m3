#include "mindmap_view.h"
#include "html_export.h"
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QGraphicsItem>
#include <QGraphicsProxyWidget>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneWheelEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QPlainTextEdit>
#include <QShortcut>
#include <QGraphicsScene>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsTextItem>
#include <QMouseEvent>
#include <QPainter>
#include <QScopeGuard>
#include <QPainterPathStroker>
#include <QResizeEvent>
#include <QScrollBar>
#include <limits>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QWheelEvent>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace m3::qt {
namespace {
// A child may deliberately ignore wheel input at its scroll limit. Keep it inside
// the embedded region instead of letting QGraphicsView scroll/zoom the canvas.
class NodeWidgetProxy final : public QGraphicsProxyWidget {
public:
    explicit NodeWidgetProxy(QGraphicsItem *parent = nullptr) : QGraphicsProxyWidget(parent) {}
protected:
    void wheelEvent(QGraphicsSceneWheelEvent *event) override {
        QGraphicsProxyWidget::wheelEvent(event);
        event->accept();
    }
    void keyPressEvent(QKeyEvent *event) override {
        QGraphicsProxyWidget::keyPressEvent(event);
        event->accept();
    }
    void contextMenuEvent(QGraphicsSceneContextMenuEvent *event) override {
        // Qt's default proxy implementation drops context menus unless this exact
        // proxy has focus. Pointer context menus belong to the hit QWidget even
        // when another proxy/control owns focus; delivering one must not steal it.
        QWidget *embedded = widget();
        event->accept();
        if (!embedded || !embedded->isVisible() || !embedded->isEnabled()) return;
        QWidget *receiver = embedded->childAt(event->pos().toPoint());
        if (!receiver) receiver = embedded;
        const QPoint position = receiver->mapFrom(embedded, event->pos().toPoint());
        QContextMenuEvent translated(static_cast<QContextMenuEvent::Reason>(event->reason()),
                                    position, event->screenPos(), event->modifiers());
        // Preserve QWidget's Default/Custom/Actions context-menu policy. A receiver
        // may destroy the editor; do not touch the proxy after synchronous delivery.
        QCoreApplication::sendEvent(receiver, &translated);
    }
};
void blockRetiredWidgetSignals(QObject *object) {
    // Keep Qt's ownership/model connections intact. In particular, destroyed()
    // is delivered even while signals are blocked, so proxy teardown still works.
    object->blockSignals(true);
    for (auto *child : object->children()) blockRetiredWidgetSignals(child);
}
QColor blendColor(const QColor &foreground, const QColor &background, int percent) {
    const qreal weight = percent * foreground.alphaF() / 100;
    return QColor(qRound(foreground.red() * weight + background.red() * (1 - weight)),
                  qRound(foreground.green() * weight + background.green() * (1 - weight)),
                  qRound(foreground.blue() * weight + background.blue() * (1 - weight)));
}
QColor defaultStrokeColor(const QPalette &palette) {
    const QColor foreground = palette.color(QPalette::Text);
    const QColor background = palette.color(QPalette::Base);
    const auto blend = [&](int percent) {
        return blendColor(foreground, background, percent);
    };
    const auto luminance = [](const QColor &color) {
        const auto linear = [](qreal channel) {
            return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
    };
    const qreal backgroundLuminance = luminance(background);
    const auto readable = [&](const QColor &color) {
        const qreal value = luminance(color);
        return (std::max(value, backgroundLuminance) + 0.05) / (std::min(value, backgroundLuminance) + 0.05) >= 3;
    };
    const QColor fullForeground = blend(100);
    if (!readable(fullForeground)) return foreground;
    for (int percent = 65; percent < 100; percent += 5) {
        const QColor stroke = blend(percent);
        if (readable(stroke)) return stroke;
    }
    return fullForeground;
}
QString resolveFontFamily(const QString &families) {
    if (families.isEmpty()) return {};
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    auto installed = QFontDatabase::families();
#else
    auto installed = QFontDatabase().families();
#endif
    for (auto &family : installed) {
        const int foundry = family.indexOf(QLatin1Char('['));
        const int end = family.lastIndexOf(QLatin1Char(']'));
        if (foundry >= 0 && end > foundry) family.remove(foundry, end - foundry + 1);
        family = family.trimmed();
    }
    for (const auto &candidate : families.split(QLatin1Char(','))) {
        const QString requested = candidate.trimmed();
        if (requested.isEmpty()) continue;
        for (const auto &family : installed)
            if (requested.compare(family, Qt::CaseInsensitive) == 0) return family;
    }
    return {};
}
constexpr qreal tagHorizontalPadding = 6;
constexpr qreal tagVerticalPadding = 3;
constexpr qreal tagGap = 4;
constexpr qreal topicTagGap = 6;
constexpr qreal tagCornerRadius = 4;
constexpr qreal nodeControlSize = 20;
constexpr qreal nodeControlGap = 4;
class NodeExpansionItem final : public QGraphicsItem {
public:
    NodeExpansionItem(bool expanded, bool childrenOnLeft, const QPalette &palette, QGraphicsItem *parent)
        : QGraphicsItem(parent), expanded(expanded), childrenOnLeft(childrenOnLeft), colors(palette) {
        setAcceptedMouseButtons(Qt::NoButton);
        setAcceptHoverEvents(true);
    }
    QRectF boundingRect() const override {
        return QRectF(0, 0, nodeControlGap + nodeControlSize, nodeControlSize);
    }
    QPainterPath shape() const override { QPainterPath path; path.addRect(boundingRect()); return path; }
    QRectF circleRect() const {
        return childrenOnLeft ? boundingRect().adjusted(0, 0, -nodeControlGap, 0)
                              : boundingRect().adjusted(nodeControlGap, 0, 0, 0);
    }
    void setHoverState(bool active, bool highlighted) {
        highlighted = active && highlighted;
        if (hoverActive == active && hovered == highlighted) return;
        hoverActive = active;
        hovered = highlighted;
        update();
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        if (!hoverActive) return;
        const QPointF center = circleRect().center();
        p->setPen(QPen(colors.color(hovered ? QPalette::HighlightedText : QPalette::ButtonText), 1));
        p->setBrush(colors.color(hovered ? QPalette::Highlight : QPalette::Base));
        p->drawEllipse(circleRect().adjusted(0.5, 0.5, -0.5, -0.5));
        const qreal arm = nodeControlSize / 5;
        p->drawLine(center - QPointF(arm, 0), center + QPointF(arm, 0));
        if (!expanded) p->drawLine(center - QPointF(0, arm), center + QPointF(0, arm));
    }
private:
    bool expanded, childrenOnLeft;
    QPalette colors;
    bool hoverActive = false;
    bool hovered = false;
};
class LinkCreationHandle final : public QGraphicsItem {
public:
    explicit LinkCreationHandle(const QPalette &palette) : colors(palette) {
        setZValue(3);
        setAcceptedMouseButtons(Qt::NoButton);
        setAcceptHoverEvents(true);
        setCursor(Qt::CrossCursor);
        setToolTip(QCoreApplication::translate("m3::qt::MindMapView", "Drag to create a link"));
    }
    QRectF boundingRect() const override {
        return QRectF(0, -nodeControlSize, nodeControlSize, nodeControlSize);
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        p->setPen(QPen(colors.color(hovered ? QPalette::HighlightedText : QPalette::ButtonText), 1));
        p->setBrush(colors.color(hovered ? QPalette::Highlight : QPalette::Base));
        p->drawEllipse(boundingRect().adjusted(0.5, 0.5, -0.5, -0.5));
        // Lucide: https://lucide.dev/icons/waypoints; notice: third_party/lucide/LICENSE.
        static const QPainterPath glyph = [] {
            QPainterPath path;
            path.moveTo(10.586, 5.414);
            path.lineTo(5.414, 10.586);
            path.moveTo(18.586, 13.414);
            path.lineTo(13.414, 18.586);
            path.moveTo(6, 12);
            path.lineTo(18, 12);
            path.addEllipse(QPointF(12, 20), 2, 2);
            path.addEllipse(QPointF(12, 4), 2, 2);
            path.addEllipse(QPointF(20, 12), 2, 2);
            path.addEllipse(QPointF(4, 12), 2, 2);
            return path;
        }();
        p->save();
        p->translate(2, 2 - nodeControlSize);
        p->scale((nodeControlSize - 4) / 24, (nodeControlSize - 4) / 24);
        p->setRenderHint(QPainter::Antialiasing);
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(colors.color(hovered ? QPalette::HighlightedText : QPalette::ButtonText),
                       2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPath(glyph);
        p->restore();
    }
protected:
    void hoverEnterEvent(QGraphicsSceneHoverEvent *) override { hovered = true; update(); }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *) override { hovered = false; update(); }
private:
    QPalette colors;
    bool hovered = false;
};
class NoteEditHandle final : public QGraphicsItem {
public:
    NoteEditHandle(const QColor &foreground, QGraphicsItem *parent)
        : QGraphicsItem(parent), foreground(foreground) {
        setAcceptedMouseButtons(Qt::NoButton);
        setAcceptHoverEvents(true);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QCoreApplication::translate("m3::qt::MindMapEditor", "Edit Note"));
    }
    QRectF boundingRect() const override {
        return QRectF(0, 0, nodeControlSize, nodeControlSize);
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        if (hovered) {
            QColor fill = foreground;
            fill.setAlpha(28);
            p->setPen(Qt::NoPen);
            p->setBrush(fill);
            p->drawRoundedRect(boundingRect(), 3, 3);
        }
        // Lucide: https://lucide.dev/icons/sticky-note; notice: third_party/lucide/LICENSE.
        static const QPainterPath glyph = [] {
            QPainterPath path;
            path.moveTo(21, 9);
            path.arcTo(QRectF(16.2000072171, 6.5941142466, 4.8, 4.8),
                       -0.1405121527, 45.2438482150);
            path.lineTo(16.706, 3.706);
            path.arcTo(QRectF(12.6058857534, 2.9999927829, 4.8, 4.8),
                       44.8966639377, 45.2438482150);
            path.lineTo(5, 3);
            path.arcTo(QRectF(3, 3, 4, 4), 90, 90);
            path.lineTo(3, 19);
            path.arcTo(QRectF(3, 17, 4, 4), 180, 90);
            path.lineTo(19, 21);
            path.arcTo(QRectF(17, 17, 4, 4), 270, 90);
            path.closeSubpath();
            path.moveTo(15, 3);
            path.lineTo(15, 8);
            path.arcTo(QRectF(15, 7, 2, 2), 180, 90);
            path.lineTo(21, 9);
            return path;
        }();
        p->save();
        p->scale(nodeControlSize / 24, nodeControlSize / 24);
        p->setRenderHint(QPainter::Antialiasing);
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(foreground, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPath(glyph);
        p->restore();
    }
protected:
    void hoverEnterEvent(QGraphicsSceneHoverEvent *) override { hovered = true; update(); }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *) override { hovered = false; update(); }
private:
    QColor foreground;
    bool hovered = false;
};
class NodeLinkItem final : public QGraphicsItem {
public:
    NodeLinkItem(const QString &url, QGraphicsItem *parent)
        : QGraphicsItem(parent) {
        setAcceptedMouseButtons(Qt::NoButton);
        setAcceptHoverEvents(true);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("<qt>%1</qt>").arg(url.toHtmlEscaped()));
    }
    QRectF boundingRect() const override { return QRectF(0, 0, nodeControlSize, nodeControlSize); }
    QPainterPath shape() const override { QPainterPath path; path.addRect(boundingRect()); return path; }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        static const QColor foreground = QColor::fromRgb(0x3498db);
        if (hovered) {
            QColor fill = foreground;
            fill.setAlpha(28);
            p->setPen(Qt::NoPen);
            p->setBrush(fill);
            p->drawRoundedRect(boundingRect(), 3, 3);
        }
        // Lucide: https://lucide.dev/icons/link; notice: third_party/lucide/LICENSE.
        static const QPainterPath glyph = [] {
            QPainterPath path;
            path.moveTo(10, 13);
            path.arcTo(QRectF(9.0038252222, 5.0051070821, 10, 10),
                       216.7967790553, 98.2136076587);
            path.lineTo(20.54, 10.54);
            path.arcTo(QRectF(11.9435589714, 2.0664410286, 10, 10),
                       315.9957446136, 178.0085107728);
            path.lineTo(11.75, 5.18);
            path.moveTo(14, 11);
            path.arcTo(QRectF(4.9961747778, 8.9948929179, 10, 10),
                       36.7967790553, 98.2136076587);
            path.lineTo(3.46, 13.46);
            path.arcTo(QRectF(2.0564410286, 11.9335589714, 10, 10),
                       135.9957446136, 178.0085107728);
            path.lineTo(12.24, 18.82);
            return path;
        }();
        p->save();
        p->scale(nodeControlSize / 24, nodeControlSize / 24);
        p->setRenderHint(QPainter::Antialiasing);
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(foreground, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p->drawPath(glyph);
        p->restore();
    }
protected:
    void hoverEnterEvent(QGraphicsSceneHoverEvent *) override { hovered = true; update(); }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *) override { hovered = false; update(); }
private:
    bool hovered = false;
};
QSizeF imageSize(const NodeImage &image, const QImage &pixels) {
    if (pixels.isNull() && image.width > 0 && image.height > 0) {
        const double longest = std::max(image.width, image.height);
        const double bounded = std::min(longest, 4096.0);
        return {image.width / longest * bounded, image.height / longest * bounded};
    }
    const double naturalWidth = pixels.isNull() ? 120.0 : pixels.width();
    const double naturalHeight = pixels.isNull() ? 90.0 : pixels.height();
    const double naturalLongest = std::max(naturalWidth, naturalHeight);
    const double w = naturalWidth / naturalLongest, h = naturalHeight / naturalLongest;
    double longest = 4096;
    // Clamp before division so even imported DBL_MAX dimensions stay finite.
    if (image.width > 0) longest = std::min(longest, std::min(image.width, 4096.0) / w);
    if (image.height > 0) longest = std::min(longest, std::min(image.height, 4096.0) / h);
    if (image.width <= 0 && image.height <= 0) longest = std::min(240.0, naturalLongest);
    return {w * longest, h * longest};
}
class ImageResizeHandle final : public QGraphicsItem {
public:
    ImageResizeHandle(const QPalette &palette, QGraphicsItem *parent)
        : QGraphicsItem(parent), colors(palette) {
        setFlag(ItemIgnoresTransformations);
        setAcceptedMouseButtons(Qt::NoButton);
        setCursor(Qt::SizeFDiagCursor);
        setToolTip(QCoreApplication::translate("m3::qt::MindMapView", "Resize image"));
        hide();
    }
    QRectF boundingRect() const override { return QRectF(-5, -5, 10, 10); }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        p->setPen(QPen(colors.color(QPalette::Highlight), 1));
        p->setBrush(colors.color(QPalette::HighlightedText));
        p->drawRect(boundingRect().adjusted(0.5, 0.5, -0.5, -0.5));
    }
private:
    QPalette colors;
};
class NodeImageItem final : public QGraphicsItem {
public:
    NodeImageItem(const NodePresentation &node, const QPalette &palette, QGraphicsItem *parent)
        : QGraphicsItem(parent), pixels(node.imagePixels), rect(node.imageRectangle),
          colors(palette), failed(node.imageFailed) {
        setAcceptedMouseButtons(Qt::NoButton);
        if (!pixels.isNull()) {
            handle = new ImageResizeHandle(palette, this);
            handle->setPos(rect.bottomRight());
        }
    }
    QRectF boundingRect() const override { return rect; }
    void setRectangle(const QRectF &rectangle) {
        prepareGeometryChange();
        rect = rectangle;
        if (handle) handle->setPos(rect.bottomRight());
        update();
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        if (!pixels.isNull()) {
            p->setRenderHint(QPainter::SmoothPixmapTransform);
            p->drawImage(rect, pixels, QRectF(0, 0, pixels.width(), pixels.height()));
        } else {
            p->setPen(QPen(colors.color(QPalette::Mid), 1));
            p->setBrush(colors.color(QPalette::AlternateBase));
            p->drawRect(rect.adjusted(0.5, 0.5, -0.5, -0.5));
            p->setPen(colors.color(QPalette::Text));
            p->drawText(rect.adjusted(4, 4, -4, -4), Qt::AlignCenter | Qt::TextWordWrap,
                failed ? QCoreApplication::translate("m3::qt::MindMapView", "Image unavailable")
                       : QCoreApplication::translate("m3::qt::MindMapView", "Loading image"));
        }
    }
    QImage pixels;
    ImageResizeHandle *handle = nullptr;
private:
    QRectF rect;
    QPalette colors;
    bool failed;
};
HtmlText htmlText(QTextDocument &document, const QPointF &position, const QColor &color) {
    HtmlText result;
    result.rectangle = QRectF(position, document.size());
    result.font = document.defaultFont();
    result.color = color;
    result.tabStopDistance = document.defaultTextOption().tabStopDistance();
    result.lines.reserve(document.lineCount());
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        const auto *layout = block.layout();
        const QString text = block.text();
        for (int i = 0; i < layout->lineCount(); ++i) {
            const auto line = layout->lineAt(i);
            QString value = text.mid(line.textStart(), line.textLength());
            if (i + 1 == layout->lineCount() && block.next().isValid()) value += QLatin1Char('\n');
            result.lines.push_back({std::move(value), QRectF(layout->position() + line.naturalTextRect().topLeft(),
                                    QSizeF(line.naturalTextWidth(), line.height())), block.textDirection()});
        }
    }
    return result;
}
class NodeItem final : public QGraphicsItem {
public:
    QString id, topic, hyperlink;
    bool expanded, hasChildren, childrenOnLeft, hasNote;
    bool dropTarget = false;
    QRectF rect;
    std::vector<QRectF> tagRectangles;
    QPalette colors;
    QColor backgroundColor, branchColor, strokeColor, tagStrokeColor;
    QGraphicsTextItem *label;
    std::optional<NodeImage> image;
    NodeImageItem *imageItem = nullptr;
    NodeExpansionItem *expansionItem = nullptr;
    NoteEditHandle *noteItem = nullptr;
    NodeItem(NodePresentation node, const QPalette &palette, const QColor &stroke,
             const QColor &tagStroke, HtmlNode *html = nullptr)
        : id(node.id), topic(std::move(node.topic)), hyperlink(node.hyperlink),
          expanded(node.expanded), hasChildren(node.hasChildren), childrenOnLeft(node.childrenOnLeft),
          hasNote(node.hasNote),
          rect(QPointF(), node.rectangle.size()), colors(palette),
          backgroundColor(node.style.backgroundColor.isValid() ? node.style.backgroundColor : palette.color(QPalette::Button)),
          branchColor(node.style.branchColor), strokeColor(stroke), tagStrokeColor(tagStroke) {
        if (html) {
            html->id = id;
            html->hyperlink = hyperlink;
            html->rectangle = node.rectangle;
            html->background = backgroundColor;
            html->border = branchColor.isValid() ? branchColor : strokeColor;
            html->hasChildren = hasChildren;
            html->expanded = expanded;
            html->foldRectangle = QRectF(affordance().center() - QPointF(6, 6), QSizeF(12, 12));
            if (node.image && !node.image->url.isEmpty()) {
                html->image.emplace();
                auto &visualImage = *html->image;
                visualImage.rectangle = node.imageRectangle;
                visualImage.pixels = node.imagePixels;
                visualImage.failed = node.imageFailed;
                if (visualImage.pixels.isNull()) {
                    QTextDocument placeholder;
                    placeholder.setDocumentMargin(0);
                    placeholder.setDefaultFont(node.text->defaultFont());
                    QTextOption option(Qt::AlignCenter);
                    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
                    placeholder.setDefaultTextOption(option);
                    placeholder.setPlainText(visualImage.failed
                        ? QCoreApplication::translate("m3::qt::MindMapView", "Image unavailable")
                        : QCoreApplication::translate("m3::qt::MindMapView", "Loading image"));
                    placeholder.setTextWidth(qMax(qreal(1), visualImage.rectangle.width() - 8));
                    visualImage.placeholder = htmlText(placeholder,
                        QPointF(4, (visualImage.rectangle.height() - placeholder.size().height()) / 2),
                        colors.color(QPalette::Text));
                }
            }
        }
        image = node.image;
        if (image && !image->url.isEmpty()) imageItem = new NodeImageItem(node, palette, this);
        setPos(node.rectangle.topLeft());
        setZValue(2);
        setFlag(ItemIsSelectable);
        setAcceptHoverEvents(hasChildren);
        setFiltersChildEvents(hasChildren);
        if (hasChildren) {
            expansionItem = new NodeExpansionItem(expanded, childrenOnLeft, palette, this);
            expansionItem->setPos(childrenOnLeft ? rect.left() - nodeControlGap - nodeControlSize : rect.right(),
                                  rect.center().y() - nodeControlSize / 2);
        }
        auto addText = [this](std::unique_ptr<QTextDocument> text, const QPointF &position,
                              const QColor &color, HtmlText *htmlTextBlock = nullptr) {
            if (htmlTextBlock) *htmlTextBlock = htmlText(*text, position, color);
            auto *item = new QGraphicsTextItem(this);
            // setDocument borrows; QObject parenting makes the text item sole owner.
            text->setParent(item);
            item->setDocument(text.release());
            item->setDefaultTextColor(color);
            item->setTextInteractionFlags(Qt::NoTextInteraction);
            item->setPos(position);
            return item;
        };
        const QColor textColor = node.style.textColor.isValid() ? node.style.textColor : colors.color(QPalette::Text);
        if (node.iconText) {
            if (html) html->icons.emplace();
            addText(std::move(node.iconText), node.iconPosition, textColor, html ? &*html->icons : nullptr);
        }
        label = addText(std::move(node.text), node.textPosition, textColor, html ? &html->topic : nullptr);
        tagRectangles.reserve(node.tags.size());
        if (html) html->tags.reserve(node.tags.size());
        for (auto &tag : node.tags) {
            tagRectangles.push_back(tag.rectangle);
            if (html) {
                html->tags.push_back({tag.rectangle, htmlText(*tag.text,
                    QPointF(tagHorizontalPadding, tagVerticalPadding), colors.color(QPalette::Text))});
            }
            auto *item = addText(std::move(tag.text),
                                 tag.rectangle.topLeft() + QPointF(tagHorizontalPadding, tagVerticalPadding),
                                 colors.color(QPalette::Text));
            item->setAcceptedMouseButtons(Qt::NoButton);
        }
        if (!hyperlink.isEmpty()) {
            auto *indicator = new NodeLinkItem(hyperlink, this);
            indicator->setPos(rect.right() - 12 - nodeControlSize,
                              rect.center().y() - nodeControlSize / 2);
            if (html) html->linkRectangle = indicator->mapRectToParent(indicator->boundingRect());
        }
    }
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override {
        if (change == ItemSelectedHasChanged && imageItem && imageItem->handle)
            imageItem->handle->setVisible(value.toBool());
        return QGraphicsItem::itemChange(change, value);
    }
    QRectF affordance() const {
        return QRectF(childrenOnLeft ? rect.left() - nodeControlGap - nodeControlSize : rect.right() + nodeControlGap,
                      rect.center().y() - nodeControlSize / 2, nodeControlSize, nodeControlSize);
    }
    QRectF boundingRect() const override { return rect.adjusted(-2, -2, 2, 2); }
    QPainterPath shape() const override { QPainterPath path; path.addRoundedRect(rect, 8, 8); return path; }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        p->setPen(QPen(branchColor.isValid() ? branchColor :
                       (dropTarget || isSelected() ? colors.color(QPalette::Highlight) : strokeColor),
                       dropTarget || isSelected() ? 3 : 1, dropTarget ? Qt::DashLine : Qt::SolidLine));
        p->setBrush(backgroundColor);
        p->drawRoundedRect(rect, 8, 8);
        p->setPen(QPen(tagStrokeColor, 1));
        p->setBrush(colors.color(QPalette::Base));
        for (const auto &rectangle : tagRectangles)
            p->drawRoundedRect(rectangle.adjusted(0.5, 0.5, -0.5, -0.5), tagCornerRadius, tagCornerRadius);
    }
protected:
    bool sceneEventFilter(QGraphicsItem *watched, QEvent *event) override {
        // Accepting children receive hover moves instead of their parent.
        if (event->type() == QEvent::GraphicsSceneHoverEnter || event->type() == QEvent::GraphicsSceneHoverMove)
            updateExpansionHover(watched->mapToItem(this, static_cast<QGraphicsSceneHoverEvent *>(event)->pos()));
        return false;
    }
    void hoverEnterEvent(QGraphicsSceneHoverEvent *event) override { updateExpansionHover(event->pos()); }
    void hoverMoveEvent(QGraphicsSceneHoverEvent *event) override { updateExpansionHover(event->pos()); }
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *) override {
        if (expansionItem) expansionItem->setHoverState(false, false);
    }
private:
    void updateExpansionHover(const QPointF &position) {
        if (expansionItem) expansionItem->setHoverState(true, affordance().contains(position));
    }
};
QString semanticTopic(const QGraphicsTextItem *label) {
    // Node labels may include display-only numbering; link labels remain authored text.
    if (const auto *node = dynamic_cast<const NodeItem *>(label->parentItem())) return node->topic;
    return label->toPlainText();
}
QRectF placeLabel(const QRectF &initial, const std::vector<QRectF> &occupied) {
    auto collision = [&](const QRectF &candidate) {
        return std::find_if(occupied.begin(), occupied.end(), [&](const QRectF &obstacle) {
            return candidate.adjusted(-4, -4, 4, 4).intersects(obstacle);
        });
    };
    if (collision(initial) == occupied.end()) return initial;
    QRectF best;
    qreal bestDistance = std::numeric_limits<qreal>::infinity();
    // Try each cardinal direction. Movement is monotonic, so each encountered
    // obstacle is passed permanently; choose the closest unobstructed position.
    for (int direction = 0; direction < 4; ++direction) {
        QRectF candidate = initial;
        for (auto obstacle = collision(candidate); obstacle != occupied.end(); obstacle = collision(candidate)) {
            // Leave one pixel beyond the 8px round-capped leader hit stroke.
            // Also clear rounding through moveRight/Bottom and adjusted().
            const qreal gap = 5 + 8 * std::numeric_limits<qreal>::epsilon() *
                std::max({qreal(1), std::abs(obstacle->left()), std::abs(obstacle->right()),
                          std::abs(obstacle->top()), std::abs(obstacle->bottom()), candidate.width(), candidate.height()});
            switch (direction) {
            case 0: candidate.moveBottom(obstacle->top() - gap); break;
            case 1: candidate.moveTop(obstacle->bottom() + gap); break;
            case 2: candidate.moveRight(obstacle->left() - gap); break;
            case 3: candidate.moveLeft(obstacle->right() + gap); break;
            }
        }
        const QPointF displacement = candidate.topLeft() - initial.topLeft();
        const qreal distance = QPointF::dotProduct(displacement, displacement);
        if (distance < bestDistance) { bestDistance = distance; best = candidate; }
    }
    return best;
}
// Cross-links are drawn after layout: node rectangles are immutable obstacles.
class LinkRouter {
public:
    explicit LinkRouter(const std::vector<QRectF> &nodes) : nodes(nodes) {}
    QPainterPath route(const QPainterPath &preferred, const QRectF &source,
                       const QRectF &target, size_t lane = 0) const {
        if (clear(preferred, source, target)) return preferred;
        // Separate detour lanes without inflating obstacles enough to seal
        // narrow sibling gaps. Retry closer corners when a lane is obstructed.
        for (qreal padding : {qreal(10 + 6 * lane), qreal(6), qreal(0)}) {
            const auto points = shortestPath(preferred.pointAtPercent(0), preferred.pointAtPercent(1),
                                             source, target, padding);
            if (points.empty()) continue;
            QPainterPath rounded(points.front());
            for (size_t i = 1; i + 1 < points.size(); ++i) {
                const QPointF incoming = points[i - 1] - points[i], outgoing = points[i + 1] - points[i];
                const qreal before = std::hypot(incoming.x(), incoming.y());
                const qreal after = std::hypot(outgoing.x(), outgoing.y());
                const qreal radius = std::min({qreal(6), before / 2, after / 2});
                if (radius == 0) continue;
                rounded.lineTo(points[i] + incoming * (radius / before));
                rounded.quadTo(points[i], points[i] + outgoing * (radius / after));
            }
            rounded.lineTo(points.back());
            if (clear(rounded, source, target)) return rounded;
            QPainterPath path(points.front());
            for (size_t i = 1; i < points.size(); ++i) path.lineTo(points[i]);
            return path;
        }
        // Overlapping rectangles can make a boundary attachment unreachable.
        return preferred;
    }
private:
    const std::vector<QRectF> &nodes;
    bool clear(const QPainterPath &path, const QRectF &source, const QRectF &target) const {
        QPainterPathStroker stroker;
        stroker.setCapStyle(Qt::RoundCap);
        stroker.setJoinStyle(Qt::RoundJoin);
        stroker.setWidth(8); // Keep the selectable stroke clear as well as the ink.
        const QPainterPath stroke = stroker.createStroke(path);
        for (const auto &node : nodes) {
            const QRectF obstacle = node == source || node == target
                ? node.adjusted(5, 5, -5, -5) : node.adjusted(-2, -2, 2, 2);
            if (stroke.intersects(obstacle)) return false;
        }
        return true;
    }
    static bool crosses(const QPointF &from, const QPointF &to, const QRectF &rect) {
        // Clip the segment against the OPEN rectangle. A tangent/corner touch
        // is legal; bounding-box intersection or a path's implicit fill is not.
        qreal enter = 0, leave = 1;
        auto clip = [&](qreal position, qreal delta, qreal low, qreal high) {
            const qreal epsilon = 16 * std::numeric_limits<qreal>::epsilon() *
                std::max({qreal(1), std::abs(low), std::abs(high), std::abs(position)});
            low += epsilon;
            high -= epsilon;
            if (delta == 0) return position > low && position < high;
            qreal first = (low - position) / delta, last = (high - position) / delta;
            if (first > last) std::swap(first, last);
            enter = std::max(enter, first);
            leave = std::min(leave, last);
            return enter < leave;
        };
        return clip(from.x(), to.x() - from.x(), rect.left(), rect.right()) &&
               clip(from.y(), to.y() - from.y(), rect.top(), rect.bottom());
    }
    std::vector<QPointF> shortestPath(const QPointF &from, const QPointF &to,
                                     const QRectF &source, const QRectF &target, qreal padding) const {
        std::vector<QPointF> vertices{from, to};
        std::vector<QRectF> obstacles;
        vertices.reserve(2 + 4 * nodes.size());
        obstacles.reserve(nodes.size());
        for (const auto &node : nodes) {
            // Endpoint attachments lie on the original boundary, not inside an
            // inflated obstacle. Their padded corners still provide exit routes.
            const qreal clearance = std::min(qreal(6), padding);
            obstacles.push_back(node == source || node == target ? node : node.adjusted(-clearance, -clearance, clearance, clearance));
            const qreal gap = padding + 2;
            const QRectF corners = node.adjusted(-gap, -gap, gap, gap);
            for (const auto &corner : {corners.topLeft(), corners.topRight(), corners.bottomRight(), corners.bottomLeft()})
                vertices.push_back(corner);
        }
        const size_t count = vertices.size();
        std::vector<qreal> distance(count, std::numeric_limits<qreal>::infinity());
        std::vector<size_t> previous(count, count);
        std::vector<bool> visited(count, false);
        distance[0] = 0;
        // Lazy visibility edges avoid a dense adjacency matrix. Fixed vertex
        // order and strict comparisons break equal-distance ties deterministically.
        for (size_t step = 0; step < count; ++step) {
            size_t current = count;
            qreal best = std::numeric_limits<qreal>::infinity();
            for (size_t i = 0; i < count; ++i)
                if (!visited[i] && distance[i] < best) { best = distance[i]; current = i; }
            if (current == count) return {};
            if (current == 1) {
                std::vector<QPointF> result;
                for (size_t i = 1; i != count; i = previous[i]) result.push_back(vertices[i]);
                std::reverse(result.begin(), result.end());
                return result;
            }
            visited[current] = true;
            for (size_t next = 0; next < count; ++next) {
                if (visited[next]) continue;
                const QPointF delta = vertices[next] - vertices[current];
                const qreal candidate = best + std::hypot(delta.x(), delta.y());
                if (candidate >= distance[next]) continue;
                if (std::any_of(obstacles.begin(), obstacles.end(), [&](const QRectF &obstacle) {
                    return crosses(vertices[current], vertices[next], obstacle);
                })) continue;
                distance[next] = candidate;
                previous[next] = current;
            }
        }
        return {};
    }
};
class LinkItem final : public QGraphicsItem {
public:
    QString id, source, target;
    QPainterPath curve, hit, leader;
    QPolygonF sourceArrow, targetArrow;
    QPalette colors;
    QColor strokeColor;
    QGraphicsTextItem *label;
    LinkItem(const LinkPresentation &link, QPainterPath path, const QFont &font, const QPalette &palette,
             const QColor &stroke, std::vector<QRectF> &occupied, const LinkRouter &router,
             const QRectF &source, const QRectF &target)
        : id(link.id), source(link.source), target(link.target), curve(std::move(path)), colors(palette),
          strokeColor(stroke) {
        setZValue(1);
        setFlag(ItemIsSelectable);
        auto arrow = [this](qreal endPercent, qreal innerPercent) {
            QPolygonF result;
            const QPointF end = curve.pointAtPercent(endPercent);
            QPointF tangent = end - curve.pointAtPercent(innerPercent);
            const qreal length = std::hypot(tangent.x(), tangent.y());
            if (length > 0) {
                tangent /= length;
                const QPointF normal(-tangent.y(), tangent.x());
                result << end << end - tangent * 9 + normal * 3 << end - tangent * 9 - normal * 3;
            }
            return result;
        };
        if (link.direction == LinkDirection::Backward || link.direction == LinkDirection::Both)
            sourceArrow = arrow(0, 0.001);
        if (link.direction == LinkDirection::Forward || link.direction == LinkDirection::Both)
            targetArrow = arrow(1, 0.999);
        QPainterPathStroker stroker;
        stroker.setCapStyle(Qt::RoundCap);
        stroker.setJoinStyle(Qt::RoundJoin);
        stroker.setWidth(8);
        hit = stroker.createStroke(curve);
        for (const auto *arrowHead : {&sourceArrow, &targetArrow}) {
            if (!arrowHead->isEmpty()) { QPainterPath outline; outline.addPolygon(*arrowHead); hit = hit.united(outline); }
        }
        label = new QGraphicsTextItem(this);
        label->setFont(font);
        label->document()->setDocumentMargin(0);
        label->setPlainText(link.topic);
        label->setDefaultTextColor(colors.color(QPalette::Text));
        label->setTextInteractionFlags(Qt::NoTextInteraction);
        const QSizeF size = label->boundingRect().size();
        const QPointF anchor = curve.pointAtPercent(0.5);
        const QRectF preferred(anchor - QPointF(size.width() / 2, size.height()), size);
        label->setPos(preferred.topLeft());
        label->setVisible(!link.topic.isEmpty());
        // Empty topics retain an editing anchor, not a collision or hit rectangle.
        if (!link.topic.isEmpty()) {
            const QRectF placed = placeLabel(preferred, occupied);
            label->setPos(placed.topLeft());
            occupied.push_back(placed);
            if (placed != preferred) {
                // Retain the route's midpoint anchor without putting text under
                // nodes or other labels. The leader shares the link's hit area.
                leader.moveTo(anchor);
                leader.lineTo(QPointF(std::clamp(anchor.x(), placed.left(), placed.right()),
                                      std::clamp(anchor.y(), placed.top(), placed.bottom())));
                leader = router.route(leader, source, target);
                hit = hit.united(stroker.createStroke(leader));
            }
            QPainterPath textShape;
            textShape.addRect(label->mapRectToParent(label->boundingRect()));
            hit = hit.united(textShape);
        }
    }
    QRectF boundingRect() const override { return hit.boundingRect().adjusted(-2, -2, 2, 2); }
    QPainterPath shape() const override { return hit; }
    QPen curvePen() const {
        return QPen(isSelected() ? colors.color(QPalette::Highlight) : strokeColor,
                    isSelected() ? 2 : 1, Qt::DashLine);
    }
    QPen leaderPen() const {
        return QPen(isSelected() ? colors.color(QPalette::Highlight) : strokeColor, 1, Qt::DotLine);
    }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        const QPen pen = curvePen();
        p->setBrush(Qt::NoBrush);
        p->setPen(pen);
        p->drawPath(curve);
        if (!leader.isEmpty()) {
            p->setPen(leaderPen());
            p->drawPath(leader);
        }
        p->setPen(Qt::NoPen);
        p->setBrush(pen.color());
        if (!sourceArrow.isEmpty()) p->drawPolygon(sourceArrow);
        if (!targetArrow.isEmpty()) p->drawPolygon(targetArrow);
    }
};
class LinkEndpointHandle final : public QGraphicsItem {
public:
    LinkItem *link;
    bool source;
    LinkEndpointHandle(LinkItem *link, bool source, const QPalette &palette)
        : link(link), source(source), colors(palette) {
        setFlag(ItemIgnoresTransformations);
        setAcceptedMouseButtons(Qt::NoButton);
        setZValue(3);
        setCursor(Qt::OpenHandCursor);
        setToolTip(source ? QCoreApplication::translate("m3::qt::MindMapView", "Drag to change source")
                          : QCoreApplication::translate("m3::qt::MindMapView", "Drag to change destination"));
        setPos(link->mapToScene(link->curve.pointAtPercent(source ? 0 : 1)));
    }
    QRectF boundingRect() const override { return QRectF(-5, -5, 10, 10); }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *, QWidget *) override {
        p->setPen(QPen(colors.color(QPalette::Highlight), 1));
        p->setBrush(colors.color(QPalette::HighlightedText));
        p->drawRect(boundingRect().adjusted(0.5, 0.5, -0.5, -0.5));
    }
private:
    QPalette colors;
};
QPointF boundary(const QRectF &rect, const QPointF &towards) {
    const QPointF delta = towards - rect.center();
    const qreal x = delta.x() == 0 ? std::numeric_limits<qreal>::infinity() : rect.width() / (2 * std::abs(delta.x()));
    const qreal y = delta.y() == 0 ? std::numeric_limits<qreal>::infinity() : rect.height() / (2 * std::abs(delta.y()));
    return rect.center() + delta * std::min(x, y);
}
std::unique_ptr<QGraphicsScene> buildScene(Presentation presentation, const QFont &font,
                                           const QPalette &palette, bool showTreeEdges, HtmlMap *html = nullptr) {
    auto replacement = std::make_unique<QGraphicsScene>();
    const QColor stroke = defaultStrokeColor(palette);
    const QColor tagStroke = blendColor(palette.color(QPalette::Text), palette.color(QPalette::Base), 40);
    if (html) {
        html->tagBorder = tagStroke;
        html->nodes.reserve(presentation.nodes.size());
        if (showTreeEdges) html->treeEdges.reserve(presentation.treeEdges.size());
        html->links.reserve(presentation.links.size());
    }
    QHash<QString, const NodePresentation *> nodePresentations;
    std::vector<QRectF> nodes;
    nodes.reserve(presentation.nodes.size());
    std::vector<QRectF> occupied;
    occupied.reserve(presentation.nodes.size() + presentation.links.size());
    for (const auto &node : presentation.nodes) {
        nodePresentations.insert(node.id, &node);
        nodes.push_back(node.rectangle);
        occupied.push_back(node.rectangle.adjusted(-2, -2, 2, 2));
    }
    if (showTreeEdges) for (const auto &edge : presentation.treeEdges) {
        const auto *target = nodePresentations.value(edge.target);
        const QRectF parent = nodePresentations.value(edge.source)->rectangle, child = target->rectangle;
        QPainterPath path;
        if (presentation.outline) {
            const qreal trunk = parent.left() + 16;
            path.moveTo(trunk, parent.bottom());
            path.lineTo(trunk, child.center().y());
            path.lineTo(child.left(), child.center().y());
        } else {
            const bool right = child.center().x() > parent.center().x();
            const QPointF from(right ? parent.right() : parent.left(), parent.center().y());
            const QPointF to(right ? child.left() : child.right(), child.center().y());
            const qreal middle = (from.x() + to.x()) / 2;
            path.moveTo(from);
            path.cubicTo(QPointF(middle, from.y()), QPointF(middle, to.y()), to);
        }
        const QColor color = target->style.branchColor.isValid() ? target->style.branchColor : stroke;
        auto *item = replacement->addPath(path, QPen(color, 1));
        item->setAcceptedMouseButtons(Qt::NoButton);
        if (html) html->treeEdges.push_back({edge.source, edge.target, path, item->pen()});
    }
    const LinkRouter router(nodes);
    using Pair = std::pair<QString, QString>;
    std::map<Pair, std::vector<const LinkPresentation *>> groups;
    for (const auto &link : presentation.links)
        groups[{std::min(link.source, link.target), std::max(link.source, link.target)}].push_back(&link);
    for (const auto &group : groups) {
        const auto &links = group.second;
        const QRectF canonicalFrom = nodePresentations.value(group.first.first)->rectangle,
                     canonicalTo = nodePresentations.value(group.first.second)->rectangle;
        QPointF normal = canonicalTo.center() - canonicalFrom.center();
        const qreal length = std::hypot(normal.x(), normal.y());
        if (length > 0) normal = QPointF(-normal.y(), normal.x()) / length;
        for (size_t i = 0; i < links.size(); ++i) {
            const auto &link = *links[i];
            const QRectF source = nodePresentations.value(link.source)->rectangle,
                         target = nodePresentations.value(link.target)->rectangle;
            QPainterPath path;
            if (link.source == link.target) {
                const qreal radius = 36 + 18 * i;
                const QPointF from(source.right(), source.center().y()), to(source.center().x(), source.top());
                path.moveTo(from);
                const QPointF corner(source.right() + radius, source.top() - radius);
                path.cubicTo(corner, corner, to);
            } else {
                const QPointF from = boundary(source, target.center()), to = boundary(target, source.center());
                const qreal offset = 24 * (qreal(i) - (qreal(links.size()) - 1) / 2 + 1);
                path.moveTo(from);
                path.quadTo((from + to) / 2 + normal * offset, to);
            }
            path = router.route(path, source, target, i);
            auto *item = new LinkItem(link, std::move(path), font, palette, stroke, occupied, router, source, target);
            replacement->addItem(item);
            if (html) {
                HtmlLink visual;
                visual.id = item->id;
                visual.source = item->source;
                visual.target = item->target;
                visual.curve = item->curve;
                visual.leader = item->leader;
                visual.pen = item->curvePen();
                visual.leaderPen = item->leaderPen();
                visual.sourceArrow = item->sourceArrow;
                visual.targetArrow = item->targetArrow;
                if (item->label->isVisible())
                    visual.label = htmlText(*item->label->document(), item->label->pos(),
                                            item->label->defaultTextColor());
                html->links.push_back(std::move(visual));
            }
        }
    }
    // The index above borrows stable presentation nodes; do not read it after moving them.
    for (auto &node : presentation.nodes) {
        if (html) html->nodes.emplace_back();
        auto *item = new NodeItem(std::move(node), palette, stroke, tagStroke,
                                  html ? &html->nodes.back() : nullptr);
        replacement->addItem(item);
    }
    replacement->setSceneRect(replacement->itemsBoundingRect().adjusted(-32, -32, 32, 32));
    return replacement;
}
QPointF sceneCenter(const QGraphicsView &view, const QSize &viewportSize) {
    // centerOn uses width/height divided by two, not QRect's inclusive integer center.
    const QPointF midpoint(viewportSize.width() / 2.0, viewportSize.height() / 2.0);
    return view.viewportTransform().inverted().map(midpoint);
}
}
MindMapView::MindMapView(QWidget *parent, bool treeEdges) : QGraphicsView(parent), showTreeEdges(treeEdges) {
    setFrameShape(QFrame::NoFrame);
    // Host scroll-area styles can otherwise override NoFrame and add an inset.
    setStyleSheet(QStringLiteral("QGraphicsView { border: none; padding: 0px; }"));
    setScene(new QGraphicsScene(this));
    setAcceptDrops(true);
    setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    // Stable viewport dimensions prevent fit/scrollbar resize feedback.
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    for (auto *bar : {horizontalScrollBar(), verticalScrollBar()})
        connect(bar, &QScrollBar::actionTriggered, this, [this] { cancelNodeWidgetCamera(); });
    setResizeAnchor(NoAnchor);
    setTransformationAnchor(NoAnchor);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    setBackgroundBrush(palette().brush(QPalette::Base));
    if (parent) {
        parent->installEventFilter(this);
        setPalette(parent->palette());
    }
    applyStyleFont();
}
void MindMapView::setStyle(const EditorConfig::Style &value) {
    const EditorConfig::Style normalized{value.fontFamily.trimmed(), qBound(0, value.fontPointSize, 256)};
    if (style.fontFamily == normalized.fontFamily && style.fontPointSize == normalized.fontPointSize) return;
    if (style.fontFamily != normalized.fontFamily) resolvedFontFamily = resolveFontFamily(normalized.fontFamily);
    style = normalized;
    applyStyleFont();
}
void MindMapView::applyStyleFont() {
    QFont effective = parentWidget() ? parentWidget()->font() : QApplication::font();
    if (!resolvedFontFamily.isEmpty()) effective.setFamily(resolvedFontFamily);
    if (style.fontPointSize > 0) effective.setPointSize(style.fontPointSize);
    setFont(effective);
}
MindMapView::~MindMapView() {
    retireNodeWidget();
    clearNodeControls();
    clearNoteEditPress();
    clearImageResize();
    qApp->removeEventFilter(this);
    if (topicEditor) {
        disconnect(topicEditor, nullptr, this, nullptr);
        for (auto *shortcut : topicEditor->findChildren<QShortcut *>())
            disconnect(shortcut, nullptr, this, nullptr);
    }
    topicEditor.clear();
    topicLabel.clear();
}
bool MindMapView::ownsNodeWidgetObject(const QObject *object) const {
    if (!embeddedWidget) return false;
    if (widgetProxy && (object == widgetProxy || object == widgetProxy->widget())) return true;
    for (; object; object = object->parent()) if (object == embeddedWidget) return true;
    return false;
}
void MindMapView::focusCanvas(Qt::FocusReason reason) {
    const QPointer<MindMapView> guard(this);
    if (widgetProxy) widgetProxy->clearFocus();
    if (guard) setFocus(reason);
}
bool MindMapView::isWidgetItem(const QGraphicsItem *item) const {
    if (!widgetProxy) return false;
    for (; item; item = item->parentItem()) if (item == widgetProxy) return true;
    return false;
}
bool MindMapView::nodeWidgetHasFocus() const {
    if (!embeddedWidget || !widgetProxy || widgetProxy->scene() != scene()) return false;
    return ownsNodeWidgetObject(QApplication::focusWidget()) ||
        (scene()->hasFocus() && isWidgetItem(scene()->focusItem()));
}
bool MindMapView::nodeWidgetAt(const QPoint &position) const {
    return widgetProxy && widgetProxy->isVisible() && isWidgetItem(itemAt(position));
}
bool MindMapView::hasNativeGesture() const {
    return widgetMouseGrab || panning != Qt::NoButton || !pressedNodeId.isEmpty() || !draggedNodeId.isEmpty() ||
        !reconnectedLinkId.isEmpty() || !linkSourceId.isEmpty() || !resizedNodeId.isEmpty() ||
        !pressedLinkNodeId.isEmpty() || noteEditPressActive;
}
void MindMapView::anchorNodeWidgetLayout() {
    widgetLayoutChanged = true;
    widgetAnchorNode.clear();
    widgetAnchorPosition.reset();
    if (!isVisible() || pendingCenter || pendingFit || selectedNodes.size() != 1) return;
    const QString id = *selectedNodes.cbegin();
    for (auto *item : scene()->items()) {
        if (const auto *node = dynamic_cast<NodeItem *>(item); node && node->id == id) {
            widgetAnchorNode = id;
            widgetAnchorPosition = node->label->scenePos();
            return;
        }
    }
}
void MindMapView::cancelNodeWidgetCamera() {
    widgetFitActive = false;
    widgetRevealNode.clear();
    centerWidgetReveal = false;
}
void MindMapView::finishNodeWidgetUpdate() {
    const bool changed = widgetLayoutChanged;
    widgetLayoutChanged = false;
    const QString reveal = std::move(widgetRevealNode);
    widgetRevealNode.clear();
    const QRect occlusion = widgetRevealOcclusion;
    const bool center = centerWidgetReveal;
    centerWidgetReveal = false;
    // Complete the latest camera request against final QWidget geometry. Pointer
    // selection keeps its topic anchor instead; later navigation/pan/zoom wins.
    if (changed && widgetFitActive && isZoomFit()) fit(currentZoomMode);
    else if (changed && embeddedWidget && widgetNode == reveal && selectedNodes.size() == 1 && selectedNodes.contains(reveal)) {
        if (center) centerNode(reveal);
        else ensureNodeVisible(reveal, occlusion);
    }
}
void MindMapView::detachNodeWidget() {
    if (widgetProxy && widgetProxy->scene()) widgetProxy->scene()->removeItem(widgetProxy);
}
void MindMapView::retireNodeWidget() {
    if (!widgetProxy && !embeddedWidget) return;
    const QPointer<MindMapView> guard(this);
    const QPointer<QGraphicsProxyWidget> proxy = widgetProxy;
    const QPointer<QWidget> widget = embeddedWidget;
    widgetProxy.clear();
    embeddedWidget.clear();
    widgetNode.clear();
    widgetSize = {};
    widgetHint = widgetRequestedSize = {};
    // Clear the public binding before any QWidget callback. Never destroy an input
    // synchronously while its press/key/selection signal is still unwinding.
    if (widget) blockRetiredWidgetSignals(widget);
    if (proxy) {
        proxy->QObject::setParent(nullptr);
        proxy->deleteLater();
        if (proxy->scene()) proxy->scene()->removeItem(proxy);
        if (proxy) proxy->setEnabled(false);
        if (proxy) proxy->hide();
    } else if (widget) {
        widget->deleteLater();
        widget->setEnabled(false);
        if (widget) widget->hide();
    }
    if (guard) setAcceptDrops(!readOnly && !basicMode);
    if (guard) emit nodeWidgetInvalidated();
}
void MindMapView::setNodeWidget(const QString &id, QWidget *widget) {
    Q_ASSERT(widget && !widget->parentWidget() && !widget->graphicsProxyWidget() && !widget->isVisible());
    Q_ASSERT(!embeddedWidget && !widgetProxy);
    const QPointer<MindMapView> guard(this);
    const QPointer<QWidget> focused = QApplication::focusWidget();
    embeddedWidget = widget;
    widgetNode = id;
    widgetProxy = new NodeWidgetProxy;
    widgetProxy->QObject::setParent(this);
    widgetProxy->setZValue(10);
    widgetProxy->hide();
    // QWidget::updateGeometry() only notifies a QWidget parent's layout, not its
    // graphics proxy. This real zero-margin layout host gives the factory widget
    // that notification path without polling or invoking it during preparation.
    auto *container = new QWidget;
    container->hide();
    widgetProxy->setWidget(container);
    if (!guard || embeddedWidget != widget || !widgetProxy) return;
    auto *layout = new QVBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(widget);
    if (!guard || embeddedWidget != widget || !widgetProxy) return;
    const QPointer<QGraphicsProxyWidget> owner = widgetProxy;
    auto *childProxy = new NodeWidgetProxy(owner);
    childProxy->QObject::setParent(owner);
    childProxy->setWidget(widget);
    if (!guard || embeddedWidget != widget || widgetProxy != owner) return;
    container->setFocusProxy(widget);
    owner->setFocusProxy(childProxy);
    widget->show();
    if (!guard || embeddedWidget != widget || widgetProxy != owner) return;
    connect(widget, &QObject::destroyed, this, [this, owner] {
        // Deferred destruction of an old input must not clear a newer binding.
        if (owner && widgetProxy == owner) retireNodeWidget();
    });
    // QApplication filters drag entry before viewportEvent. Keep the viewport
    // eligible while an embedded child may accept drops, independently of map policy.
    setAcceptDrops(true);
    if (!guard || embeddedWidget != widget || widgetProxy != owner) return;
    measureNodeWidget(true);
    if (!guard) return;
    // Embedding a hidden input must not change the host's focus owner.
    if (focused && QApplication::focusWidget() != focused) focused->setFocus(Qt::OtherFocusReason);
}
bool MindMapView::measureNodeWidget(bool appearance) {
    if (!embeddedWidget || !widgetProxy || measuringWidget) return false;
    const QPointer<MindMapView> guard(this);
    const QPointer<QWidget> widget = embeddedWidget;
    const QPointer<QGraphicsProxyWidget> proxy = widgetProxy;
    const auto valid = [&] { return guard && widget && proxy && guard->embeddedWidget == widget; };
    measuringWidget = true;
    const auto restore = qScopeGuard([guard] { if (guard) guard->measuringWidget = false; });
    if (appearance) {
        proxy->setFont(font());
        if (!valid()) return false;
        proxy->setPalette(palette());
        if (!valid()) return false;
    }
    widget->ensurePolished();
    if (!valid()) return false;
    QSize size = widget->sizeHint();
    if (!valid()) return false;
    const QSize minimumHint = widget->minimumSizeHint();
    if (!valid()) return false;
    if (!size.isValid()) size = widget->size();
    const QSize minimum = widget->minimumSize().expandedTo(minimumHint).expandedTo(QSize(1, 1));
    const QSize maximum = widget->maximumSize().boundedTo(QSize(4096, 4096)).expandedTo(widget->minimumSize());
    size = size.expandedTo(minimum).boundedTo(maximum);
    // Keep explicit resize intent across scene installation. A changed hint starts
    // a new negotiation; applying our own cached geometry must not reset the size.
    if (size != widgetHint) {
        widgetHint = size;
        widgetRequestedSize = {};
    } else if (proxy->scene() && widgetSize.isValid() && widget->size() != widgetSize) {
        widgetRequestedSize = widget->size();
    }
    if (widgetRequestedSize.isValid()) size = widgetRequestedSize.expandedTo(minimum).boundedTo(maximum);
    const bool heightForWidth = widget->hasHeightForWidth();
    if (!valid()) return false;
    if (heightForWidth) {
        const int height = widget->heightForWidth(size.width());
        if (!valid()) return false;
        if (height >= 0) size.setHeight(qBound(qMin(minimum.height(), maximum.height()), height, maximum.height()));
    }
    if (size == widgetSize) return false;
    widgetSize = size;
    return true;
}
bool MindMapView::routeNodeWidgetEvent(QEvent *event) {
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::MouseButtonRelease: {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (!widgetMouseGrab && !nodeWidgetAt(mouse->pos())) return false;
        if (!widgetMouseGrab && hasNativeGesture()) {
            panning = Qt::NoButton;
            clearNodeClickPress();
            clearNodeDrag();
            clearLinkReconnect();
            clearLinkCreation();
            clearImageResize();
            clearNodeLinkPress();
            clearNoteEditPress();
        }
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)
            widgetMouseGrab = true;
        if (event->type() == QEvent::MouseButtonRelease && mouse->buttons() == Qt::NoButton)
            widgetMouseGrab = false;
        // Even if a callback retired the proxy, the rest of its gesture is not a
        // node click/drag or a canvas pan. Qt alone owns the child mouse grab.
        if (event->type() == QEvent::MouseButtonPress) QGraphicsView::mousePressEvent(mouse);
        else if (event->type() == QEvent::MouseButtonDblClick) QGraphicsView::mouseDoubleClickEvent(mouse);
        else if (event->type() == QEvent::MouseMove) QGraphicsView::mouseMoveEvent(mouse);
        else QGraphicsView::mouseReleaseEvent(mouse);
        return true;
    }
    case QEvent::Wheel: {
        auto *wheel = static_cast<QWheelEvent *>(event);
        if (!nodeWidgetAt(wheel->position().toPoint())) return false;
        QGraphicsView::wheelEvent(wheel);
        return true;
    }
    case QEvent::ContextMenu: {
        auto *menu = static_cast<QContextMenuEvent *>(event);
        if (!nodeWidgetAt(menu->pos()) && !(menu->reason() == QContextMenuEvent::Keyboard && nodeWidgetHasFocus()))
            return false;
        if (menu->reason() == QContextMenuEvent::Keyboard && embeddedWidget) {
            QWidget *focused = embeddedWidget->focusWidget();
            if (!focused || !ownsNodeWidgetObject(focused)) focused = embeddedWidget;
            const auto *proxy = embeddedWidget->graphicsProxyWidget();
            const QPoint local = focused->mapTo(embeddedWidget, focused->rect().center());
            const QPoint position = mapFromScene(proxy->mapToScene(local));
            QContextMenuEvent translated(menu->reason(), position, viewport()->mapToGlobal(position), menu->modifiers());
            translated.setTimestamp(menu->timestamp());
            QGraphicsView::contextMenuEvent(&translated);
        } else QGraphicsView::contextMenuEvent(menu);
        event->accept();
        return true;
    }
    default: return false;
    }
}
QGraphicsTextItem *MindMapView::findTopicLabel(QGraphicsScene *scene, const QString &id, TopicKind kind) {
    for (auto *item : scene->items()) {
        if (!item->isVisible()) continue;
        if (kind == TopicKind::Node) {
            if (auto *node = dynamic_cast<NodeItem *>(item); node && node->id == id) return node->label;
        } else {
            if (auto *link = dynamic_cast<LinkItem *>(item); link && link->id == id) return link->label;
        }
    }
    return nullptr;
}
void MindMapView::beginTopicEdit(const QString &id, const QList<QKeySequence> &acceptShortcuts) {
    beginTopicEdit(TopicKind::Node, id, acceptShortcuts);
}
void MindMapView::beginLinkTopicEdit(const QString &id, const QList<QKeySequence> &acceptShortcuts) {
    beginTopicEdit(TopicKind::Link, id, acceptShortcuts);
}
void MindMapView::beginTopicEdit(TopicKind kind, const QString &id, const QList<QKeySequence> &acceptShortcuts) {
    if (sourceEditBusy || (sourceOutlineMode && kind == TopicKind::Link) || readOnly || id.isEmpty() || selectedNodes.size() > 1) return;
    if (topicEditor && editedKind == kind && editedId == id) { topicEditor->setFocus(); return; }
    if (!findTopicLabel(scene(), id, kind)) return;
    const QString targetId = id;
    const auto shortcuts = acceptShortcuts;
    QPointer<MindMapView> guard(this);
    if (!finishTopicEdit(true) || !guard || readOnly || selectedNodes.size() > 1) return;
    // Committing can synchronously replace every scene item or remove the target.
    auto *label = findTopicLabel(scene(), targetId, kind);
    if (!label) return;
    clearLinkCreation();
    clearLinkReconnect();
    if (kind == TopicKind::Node) ensureVisible(label->parentItem());
    else ensureVisible(label->sceneBoundingRect().adjusted(-60, -20, 60, 20));
    editedId = targetId;
    editedKind = kind;
    topicLabel = label;
    topicLabelVisible = label->isVisible();
    originalTopic = semanticTopic(topicLabel);
    originalTopicDraft = originalTopic;
    if (kind == TopicKind::Node && !basicMode) originalTopicDraft.replace(QChar('#'), QStringLiteral("##"));
    auto *input = new QPlainTextEdit(viewport());
    topicEditor = input;
    input->setObjectName(QStringLiteral("topicEditor"));
    input->setAccessibleName(kind == TopicKind::Node ? tr("Topic") : tr("Link topic"));
    input->setFont(topicLabel->font());
    input->setPalette(palette());
    input->setPlainText(originalTopicDraft);
    connect(input, &QPlainTextEdit::textChanged, this, &MindMapView::updatePendingEdit);
    if (kind == TopicKind::Node && !basicMode) input->setPlaceholderText(tr("#tag adds a tag\n## types #"));
    input->setTabChangesFocus(false);
    input->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    input->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(input, &QWidget::customContextMenuRequested, this, [input](const QPoint &point) {
        // The standard menu must belong to the input for outside-event routing.
        QPointer<QMenu> menu = input->createStandardContextMenu();
        menu->setParent(input, menu->windowFlags());
        menu->exec(input->viewport()->mapToGlobal(point));
        if (menu) menu->deleteLater();
    });
    topicLabel->hide();
    updateTopicEditorGeometry();
    viewFocusPolicy = focusPolicy();
    viewportFocusPolicy = viewport()->focusPolicy();
    setFocusPolicy(Qt::NoFocus);
    viewport()->setFocusPolicy(Qt::NoFocus);
    topicAcceptShortcuts = shortcuts;
    for (const auto &sequence : topicAcceptShortcuts) {
        auto *accept = new QShortcut(sequence, input);
        accept->setContext(Qt::WidgetWithChildrenShortcut);
        connect(accept, &QShortcut::activated, this, &MindMapView::acceptTopicEdit);
    }
    input->show();
    input->setFocus(Qt::OtherFocusReason);
    input->selectAll();
    qApp->installEventFilter(this);
    emit topicEditingChanged(true);
}
void MindMapView::setTopicCommitHandler(TopicCommitHandler handler) {
    topicCommitHandler = std::move(handler);
}
void MindMapView::updatePendingEdit() {
    const bool pending = topicEditor && topicEditor->toPlainText() != originalTopicDraft;
    if (pendingEdit == pending) return;
    pendingEdit = pending;
    emit pendingEditChanged(pending);
}
void MindMapView::acceptTopicEdit() {
    if (sourceOutlineMode && sourceEditPending && topicEditor) {
        topicAcceptancePending = true;
        return;
    }
    cancelPendingTopicAcceptance();
    finishTopicEdit(true, true);
}
void MindMapView::cancelPendingTopicAcceptance() {
    topicAcceptancePending = false;
    ++topicAcceptanceGeneration;
}
void MindMapView::setSourceEditPending(bool value) {
    if (sourceEditPending == value) return;
    sourceEditPending = value;
    if (value || !topicAcceptancePending || !topicEditor) return;
    const auto generation = topicAcceptanceGeneration;
    const QPointer<QPlainTextEdit> input = topicEditor;
    QTimer::singleShot(0, this, [this, input, generation] {
        if (!input || input != topicEditor || generation != topicAcceptanceGeneration ||
            !topicAcceptancePending || sourceEditPending || sourceEditBusy ||
            !sourceOutlineMode || readOnly || !isEnabled()) return;
        acceptTopicEdit();
    });
}
bool MindMapView::finishTopicEdit(bool commit, bool restoreFocus, bool keepEditing) {
    if (!topicEditor) return true;
    if (sourceEditBusy) return commit && !pendingEdit && keepEditing;
    if (finishingTopicEdit && commit) return false;
    if (commit && sourceOutlineMode && sourceEditPending && pendingEdit) return false;
    cancelPendingTopicAcceptance();
    const QPointer<QPlainTextEdit> input = topicEditor;
    const QString id = editedId, draft = input->toPlainText();
    const TopicKind kind = editedKind;
    const QPointer<MindMapView> guard(this);
    if (commit && draft != originalTopicDraft) {
        // The controller may rebuild the scene, but the input/document/caret
        // must survive until semantic acceptance is known.
        const QString previousDraft = originalTopicDraft;
        if (topicLabel) topicLabel->setVisible(topicLabelVisible);
        topicLabel.clear();
        finishingTopicEdit = true;
        const auto handler = topicCommitHandler;
        const bool accepted = handler && handler(id, draft, previousDraft, kind == TopicKind::Link);
        if (!guard) return accepted;
        finishingTopicEdit = false;
        // A reentrant host load/read-only change may have explicitly cancelled it.
        if (!input || topicEditor != input) return accepted;
        if (!accepted || keepEditing) {
            topicLabel = findTopicLabel(scene(), id, kind);
            if (!topicLabel) {
                // A reentrant command may have removed the edited node or link.
                finishTopicEdit(false, restoreFocus);
                return accepted;
            }
            if (accepted) {
                originalTopic = semanticTopic(topicLabel);
                originalTopicDraft = draft;
            }
            topicLabelVisible = topicLabel->isVisible();
            topicLabel->hide();
            input->setFont(topicLabel->font());
            if (!guard || !input || topicEditor != input) return accepted;
            input->setPalette(palette());
            if (!guard || !input || topicEditor != input) return accepted;
            updateTopicEditorGeometry();
            if (!guard || !input || topicEditor != input) return accepted;
            if (!accepted) {
                input->setFocus(Qt::OtherFocusReason);
                // FocusOut can be delivered in the middle of Qt's focus transfer.
                if (guard) QTimer::singleShot(0, this, [this, input] {
                    if (input && topicEditor == input) input->setFocus(Qt::OtherFocusReason);
                });
                return false;
            }
            // Do not replace the input text: its cursor, selection and local undo
            // belong to the ongoing edit, including across repeated captures.
            updatePendingEdit();
            return true;
        }
    }
    if (commit && keepEditing) return true;
    topicEditor.clear();
    editedId.clear();
    originalTopic.clear();
    originalTopicDraft.clear();
    topicAcceptShortcuts.clear();
    qApp->removeEventFilter(this);
    disconnect(input, nullptr, this, nullptr);
    for (auto *shortcut : input->findChildren<QShortcut *>()) {
        shortcut->setEnabled(false);
        disconnect(shortcut, nullptr, this, nullptr);
    }
    setFocusPolicy(viewFocusPolicy);
    viewport()->setFocusPolicy(viewportFocusPolicy);
    if (topicLabel) topicLabel->setVisible(topicLabelVisible);
    topicLabel.clear();
    input->hide();
    input->deleteLater();
    emit topicEditingChanged(false);
    if (!guard) return true;
    updatePendingEdit();
    if (!guard || topicEditor) return true;
    // Explicit host acceptance does not move the camera or keyboard focus.
    if (commit && restoreFocus && kind == TopicKind::Node) ensureNodeVisible(id);
    if (restoreFocus) focusCanvas();
    return true;
}
void MindMapView::setReadOnly(bool value) {
    if (readOnly == value) return;
    ++gestureGeneration;
    readOnly = value;
    setAcceptDrops((!value && !basicMode) || embeddedWidget);
    clearLinkEndpointHandles();
    clearLinkCreation();
    clearNodeControls();
    clearImageResize();
    clearNodeLinkPress();
    clearNoteEditPress();
    clearNodeClickPress();
    clearNodeDrag();
    const QPointer<MindMapView> guard(this);
    if (value) finishTopicEdit(false, true);
    if (guard) updatePanCursor(viewport()->mapFromGlobal(QCursor::pos()));
}
void MindMapView::setBasicMode(bool value) {
    if (basicMode == value) return;
    ++gestureGeneration;
    basicMode = value;
    setAcceptDrops((!readOnly && !basicMode) || embeddedWidget);
    clearLinkCreation();
    clearNodeControls();
    clearImageResize();
    clearNoteEditPress();
    updatePanCursor(viewport()->mapFromGlobal(QCursor::pos()));
}
void MindMapView::setSourceOutlineMode(bool value) {
    if (sourceOutlineMode == value) return;
    sourceOutlineMode = value;
    ++gestureGeneration;
    clearLinkReconnect();
    clearLinkEndpointHandles();
    clearLinkCreation();
    clearNodeControls();
    clearImageResize();
    clearNodeDrag();
}
void MindMapView::updateTopicEditorGeometry() {
    if (!topicEditor || !topicLabel) return;
    const QRect label = mapFromScene(topicLabel->sceneBoundingRect()).boundingRect();
    const int margin = topicEditor->frameWidth() + int(std::ceil(topicEditor->document()->documentMargin()));
    const QFontMetrics metrics = topicEditor->fontMetrics();
    const int line = metrics.lineSpacing();
    const int placeholderWidth = metrics.size(0, topicEditor->placeholderText()).width();
    const int width = std::min(viewport()->width(),
                               std::max({120, label.width() + 2 * margin, placeholderWidth + 2 * margin}));
    const int height = std::min(viewport()->height(), std::clamp(label.height() + 2 * margin,
                                                               3 * line + 2 * margin, 8 * line + 2 * margin));
    const int x = std::clamp(label.left() - margin, 0, viewport()->width() - width);
    const int y = std::clamp(label.top() - margin, 0, viewport()->height() - height);
    topicEditor->setGeometry(x, y, width, height);
}
bool MindMapView::event(QEvent *event) {
    // Keyboard/direct-view context events bypass viewportEvent. Route them before
    // QWidget applies this canvas's CustomContextMenu policy or native gesture logic.
    if (event->type() == QEvent::ContextMenu && routeNodeWidgetEvent(event)) return true;
    const QPointer<MindMapView> gestureGuard(this);
    const bool endingGesture = event->type() == QEvent::KeyPress || event->type() == QEvent::Hide ||
        event->type() == QEvent::FocusOut || event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate;
    const auto resumeWidget = qScopeGuard([gestureGuard, endingGesture] {
        if (endingGesture && gestureGuard && !gestureGuard->hasNativeGesture()) emit gestureGuard->nativeGestureFinished();
    });
    if (event->type() == QEvent::Hide || event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate)
        widgetMouseGrab = false;
    if (event->type() == QEvent::Leave || event->type() == QEvent::Hide) pointerPosition.reset();
    handleNodeClickEvent(event);
    if (handleLinkReconnectEvent(event) || handleLinkCreationEvent(event) || handleImageResizeEvent(event) ||
        handleNodeLinkEvent(event) || handleNoteEditEvent(event) || handleNodeDragEvent(event)) return true;
    return QGraphicsView::event(event);
}
bool MindMapView::viewportEvent(QEvent *event) {
    const QPointer<MindMapView> gestureGuard(this);
    const bool endingGesture = event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::KeyPress ||
        event->type() == QEvent::Hide || event->type() == QEvent::FocusOut || event->type() == QEvent::UngrabMouse;
    const auto resumeWidget = qScopeGuard([gestureGuard, endingGesture] {
        if (endingGesture && gestureGuard && !gestureGuard->hasNativeGesture()) emit gestureGuard->nativeGestureFinished();
    });
    if (event->type() == QEvent::Hide || event->type() == QEvent::UngrabMouse) widgetMouseGrab = false;
    if (routeNodeWidgetEvent(event)) return true;
    switch (event->type()) {
    case QEvent::MouseMove:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::MouseButtonDblClick:
        pointerPosition = static_cast<QMouseEvent *>(event)->pos();
        break;
    case QEvent::Leave:
    case QEvent::Hide:
        pointerPosition.reset();
        break;
    default: break;
    }
    handleNodeClickEvent(event);
    if (handleLinkReconnectEvent(event) || handleLinkCreationEvent(event) || handleImageResizeEvent(event) ||
        handleNodeLinkEvent(event) || handleNoteEditEvent(event) || handleNodeDragEvent(event)) return true;
    return QGraphicsView::viewportEvent(event);
}
void MindMapView::setMimeDataPredicate(MimeDataPredicate predicate) {
    mimeDataPredicate = std::move(predicate);
}
void MindMapView::dragEnterEvent(QDragEnterEvent *event) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint position = event->position().toPoint();
#else
    const QPoint position = event->pos();
#endif
    if (nodeWidgetAt(position)) {
        widgetDrag = true;
        QGraphicsView::dragEnterEvent(event);
        return;
    }
    if (!isEnabled() || readOnly || basicMode || selectedNodes.size() > 1 || !event->possibleActions().testFlag(Qt::CopyAction) ||
        !mimeDataPredicate || !mimeDataPredicate(event->mimeData())) {
        // Keep receiving moves while entering through blank canvas on the way to
        // an editable embedded child, including in an otherwise read-only map.
        if (isEnabled() && embeddedWidget) event->acceptProposedAction();
        else event->ignore();
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
}
void MindMapView::dragMoveEvent(QDragMoveEvent *event) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint position = event->position().toPoint();
#else
    const QPoint position = event->pos();
#endif
    if (nodeWidgetAt(position)) {
        if (!widgetDrag) {
            QDragEnterEvent enter(position, event->possibleActions(), event->mimeData(), event->mouseButtons(), event->keyboardModifiers());
            widgetDrag = true;
            const QPointer<MindMapView> guard(this);
            QGraphicsView::dragEnterEvent(&enter);
            if (!guard) return;
        }
        QGraphicsView::dragMoveEvent(event);
        return;
    }
    if (widgetDrag) {
        widgetDrag = false;
        QDragLeaveEvent leave;
        const QPointer<MindMapView> guard(this);
        QGraphicsView::dragLeaveEvent(&leave);
        if (!guard) return;
    }
    if (!isEnabled() || readOnly || basicMode || selectedNodes.size() > 1 || !event->possibleActions().testFlag(Qt::CopyAction) ||
        !mimeDataPredicate || !mimeDataPredicate(event->mimeData()) || !viewport()->rect().contains(position) ||
        !dynamic_cast<NodeItem *>(targetAt(position))) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
}
void MindMapView::dragLeaveEvent(QDragLeaveEvent *event) {
    if (widgetDrag) {
        widgetDrag = false;
        QGraphicsView::dragLeaveEvent(event);
        return;
    }
    // Canvas MIME drags bypass scene entry, so leave must bypass the scene too.
    event->accept();
}
void MindMapView::dropEvent(QDropEvent *event) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QPoint position = event->position().toPoint();
#else
    const QPoint position = event->pos();
#endif
    if (widgetDrag || nodeWidgetAt(position)) {
        widgetDrag = false;
        QGraphicsView::dropEvent(event);
        return;
    }
    if (!isEnabled() || readOnly || basicMode || selectedNodes.size() > 1 || !event->possibleActions().testFlag(Qt::CopyAction) ||
        !mimeDataPredicate || !mimeDataPredicate(event->mimeData()) || !viewport()->rect().contains(position)) {
        event->ignore();
        return;
    }
    QString nodeId;
    {
        auto *node = dynamic_cast<NodeItem *>(targetAt(position));
        if (!node) {
            event->ignore();
            return;
        }
        nodeId = node->id;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    // The receiver may replace the scene or destroy the editor synchronously.
    emit mimeDataDropped(nodeId, event->mimeData());
}
void MindMapView::clearLinkCreation() {
    if (linkSourceId.isEmpty()) return;
    linkSourceId.clear();
    linkCreating = false;
    setDropTarget({});
    viewport()->update();
    updatePanCursor(viewport()->mapFromGlobal(QCursor::pos()));
}
bool MindMapView::handleLinkCreationEvent(QEvent *event) {
    if (event->type() == QEvent::ContextMenu && (!linkSourceId.isEmpty() || suppressLinkContextMenu)) {
        clearLinkCreation();
        suppressLinkContextMenu = false;
        event->accept();
        return true;
    }
    if (linkSourceId.isEmpty()) return false;
    switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent *>(event)->key() != Qt::Key_Escape) return false;
        if (event->type() == QEvent::KeyPress) clearLinkCreation();
        event->accept();
        return true;
    case QEvent::FocusOut:
    case QEvent::Hide:
    case QEvent::UngrabMouse:
    case QEvent::WindowDeactivate:
    case QEvent::Resize:
        clearLinkCreation();
        break;
    default: break;
    }
    return false;
}
void MindMapView::updateLinkCreation(const QPoint &position) {
    if (!linkCreating && (position - linkCreationPressPosition).manhattanLength() >= QApplication::startDragDistance())
        linkCreating = true;
    if (linkCreating) {
        linkPreviewEnd = mapToScene(position);
        setDropTarget(linkTargetAt(position, linkSourceId));
        viewport()->update();
    }
    updatePanCursor(position);
}
QString MindMapView::linkTargetAt(const QPoint &position, const QString &excluded) const {
    if (!viewport()->rect().contains(position)) return {};
    const QPointF point = mapToScene(position);
    for (auto *item : items(position)) {
        if (auto *node = dynamic_cast<NodeItem *>(item);
            node && node->isVisible() && node->shape().contains(node->mapFromScene(point)))
            return node->id == excluded ? QString() : node->id;
    }
    return {};
}
void MindMapView::drawForeground(QPainter *painter, const QRectF &rect) {
    QGraphicsView::drawForeground(painter, rect);
    if (!linkCreating && !reconnectDragging) return;
    painter->save();
    QPen pen(palette().color(QPalette::Highlight), 1.5, Qt::DashLine);
    pen.setCosmetic(true);
    painter->setPen(pen);
    if (reconnectDragging)
        painter->drawLine(reconnectFixedPosition, linkEndpointHandles[reconnectSource ? 0 : 1]->pos());
    else painter->drawLine(linkPreviewStart, linkPreviewEnd);
    painter->restore();
}
void MindMapView::clearLinkReconnect() {
    if (reconnectedLinkId.isEmpty()) return;
    if (auto *handle = linkEndpointHandles[reconnectSource ? 0 : 1]) handle->setPos(reconnectOriginalPosition);
    reconnectedLinkId.clear();
    originalEndpointId.clear();
    reconnectDragging = false;
    setDropTarget({});
    viewport()->update();
    updatePanCursor(viewport()->mapFromGlobal(QCursor::pos()));
}
void MindMapView::clearLinkEndpointHandles() {
    clearLinkReconnect();
    for (auto *&handle : linkEndpointHandles) { delete handle; handle = nullptr; }
}
bool MindMapView::handleLinkReconnectEvent(QEvent *event) {
    if (event->type() == QEvent::ContextMenu && (!reconnectedLinkId.isEmpty() || suppressReconnectMenu)) {
        clearLinkReconnect();
        suppressReconnectMenu = false;
        event->accept();
        return true;
    }
    if (reconnectedLinkId.isEmpty()) return false;
    switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent *>(event)->key() != Qt::Key_Escape) return false;
        if (event->type() == QEvent::KeyPress) clearLinkReconnect();
        event->accept();
        return true;
    case QEvent::FocusOut:
    case QEvent::Hide:
    case QEvent::UngrabMouse:
    case QEvent::WindowDeactivate:
    case QEvent::Resize:
        clearLinkReconnect();
        break;
    default: break;
    }
    return false;
}
void MindMapView::updateLinkReconnect(const QPoint &position) {
    if (!reconnectDragging && (position - reconnectPressPosition).manhattanLength() >= QApplication::startDragDistance())
        reconnectDragging = true;
    if (reconnectDragging) {
        linkEndpointHandles[reconnectSource ? 0 : 1]->setPos(mapToScene(position));
        setDropTarget(linkTargetAt(position, originalEndpointId));
        viewport()->update();
    }
    updatePanCursor(position);
}
void MindMapView::clearImageResize() {
    if (resizedNodeId.isEmpty()) return;
    if (resizedImageItem) static_cast<NodeImageItem *>(resizedImageItem)->setRectangle(initialImageRectangle);
    resizedImageItem = nullptr;
    resizedNodeId.clear();
    resizedImageUrl.clear();
    imageResizeDragging = false;
    updatePanCursor(viewport()->mapFromGlobal(QCursor::pos()));
}
bool MindMapView::handleImageResizeEvent(QEvent *event) {
    if (resizedNodeId.isEmpty()) return false;
    switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent *>(event)->key() != Qt::Key_Escape) return false;
        if (event->type() == QEvent::KeyPress) clearImageResize();
        event->accept();
        return true;
    case QEvent::ContextMenu:
        clearImageResize();
        event->accept();
        return true;
    case QEvent::FocusOut:
    case QEvent::Hide:
    case QEvent::UngrabMouse:
    case QEvent::WindowDeactivate:
    case QEvent::Resize:
        clearImageResize();
        break;
    default: break;
    }
    return false;
}
bool MindMapView::updateImageResize(const QPoint &position) {
    if (!resizedImageItem) return false;
    if (!imageResizeDragging && (position - imagePressPosition).manhattanLength() < QApplication::startDragDistance()) return true;
    const QPointF v(initialImageRectangle.width(), initialImageRectangle.height());
    const QPointF delta = mapToScene(position) - imagePressScenePosition;
    const qreal longest = std::max(v.x(), v.y());
    const qreal denominator = QPointF::dotProduct(v, v);
    if (longest <= 0 || denominator <= 0) return false;
    const qreal scale = QPointF::dotProduct(v + delta, v) / denominator;
    if (!std::isfinite(scale)) return false;
    const qreal bounded = std::clamp(scale, 16 / longest, 4096 / longest);
    const QSizeF size(v.x() * bounded, v.y() * bounded);
    if (!std::isfinite(size.width()) || !std::isfinite(size.height())) return false;
    imageResizeDragging = true;
    resizedImageSize = size;
    static_cast<NodeImageItem *>(resizedImageItem)->setRectangle(QRectF(initialImageRectangle.topLeft(), size));
    return true;
}
void MindMapView::clearNodeLinkPress() {
    pressedLinkNodeId.clear();
    pressedLinkUrl.clear();
}
bool MindMapView::handleNodeLinkEvent(QEvent *event) {
    if (pressedLinkNodeId.isEmpty()) return false;
    switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress: {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() != Qt::Key_Escape) return false;
        if (event->type() == QEvent::KeyPress) clearNodeLinkPress();
        event->accept();
        return true;
    }
    case QEvent::ContextMenu:
        event->accept();
        return true;
    case QEvent::FocusOut:
    case QEvent::Hide:
    case QEvent::UngrabMouse:
        clearNodeLinkPress();
        break;
    default: break;
    }
    return false;
}
void MindMapView::clearNoteEditPress() {
    pressedNoteNodeId.clear();
    noteEditPressActive = false;
}
bool MindMapView::handleNoteEditEvent(QEvent *event) {
    if (!noteEditPressActive) return false;
    switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
        if (static_cast<QKeyEvent *>(event)->key() != Qt::Key_Escape) return false;
        if (event->type() == QEvent::KeyPress) clearNoteEditPress();
        event->accept();
        return true;
    case QEvent::ContextMenu:
        clearNoteEditPress();
        event->accept();
        return true;
    case QEvent::FocusOut:
    case QEvent::Hide:
    case QEvent::UngrabMouse:
    case QEvent::WindowDeactivate:
    case QEvent::Resize:
    case QEvent::Wheel:
        clearNoteEditPress();
        break;
    case QEvent::EnabledChange:
        if (!isEnabled()) clearNoteEditPress();
        break;
    default: break;
    }
    return false;
}
void MindMapView::clearNodeClickPress() {
    pressedNodeId.clear();
}
void MindMapView::handleNodeClickEvent(QEvent *event) {
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::KeyPress:
    case QEvent::ContextMenu:
    case QEvent::FocusOut:
    case QEvent::Hide:
    case QEvent::UngrabMouse:
    case QEvent::WindowDeactivate:
    case QEvent::Resize:
    case QEvent::Wheel:
        ++gestureGeneration;
        clearNodeClickPress();
        break;
    case QEvent::EnabledChange:
        if (!isEnabled() || !viewport()->isEnabled()) {
            ++gestureGeneration;
            clearNodeClickPress();
        }
        break;
    case QEvent::ActivationChange:
        if (!isActiveWindow()) {
            ++gestureGeneration;
            clearNodeClickPress();
        }
        break;
    default: break;
    }
}
void MindMapView::beginNodeClickPress(const QString &id, QMouseEvent *event, quint64 generation) {
    if (id.isEmpty() || generation != gestureGeneration || !isEnabled() || !isVisible() ||
        !viewport()->isEnabled() || !viewport()->isVisible() ||
        event->button() != Qt::LeftButton || event->buttons() != Qt::LeftButton ||
        event->modifiers() != Qt::NoModifier || selectedNodes.size() != 1 || !selectedNodes.contains(id)) return;
    pressedNodeId = id;
    nodePressPosition = event->pos();
}
QString MindMapView::takeNodeClick(QMouseEvent *event) {
    QString id;
    if (!pressedNodeId.isEmpty() && isEnabled() && isVisible() &&
        viewport()->isEnabled() && viewport()->isVisible() && !nodeDragging &&
        event->button() == Qt::LeftButton && event->buttons() == Qt::NoButton &&
        event->modifiers() == Qt::NoModifier && selectedNodes.size() == 1 && selectedNodes.contains(pressedNodeId) &&
        (event->pos() - nodePressPosition).manhattanLength() < QApplication::startDragDistance() &&
        nodeBodyAt(event->pos()) == pressedNodeId) id.swap(pressedNodeId);
    clearNodeClickPress();
    return id;
}
bool MindMapView::handleNodeDragEvent(QEvent *event) {
    if (draggedNodeId.isEmpty()) return false;
    switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress: {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() != Qt::Key_Escape || key->modifiers() != Qt::NoModifier) return false;
        if (event->type() == QEvent::KeyPress) clearNodeDrag();
        event->accept();
        return true;
    }
    case QEvent::ContextMenu:
        event->accept();
        return true;
    case QEvent::FocusOut:
    case QEvent::Hide:
    case QEvent::UngrabMouse:
        clearNodeDrag();
        break;
    default: break;
    }
    return false;
}
bool MindMapView::eventFilter(QObject *watched, QEvent *event) {
    // A local stylesheet stops Qt from automatically propagating parent appearance.
    if (watched == parentWidget() &&
        (event->type() == QEvent::FontChange || event->type() == QEvent::PaletteChange)) {
        const QPointer<MindMapView> guard(this);
        if (event->type() == QEvent::FontChange) applyStyleFont();
        else setPalette(parentWidget()->palette());
        return !guard;
    }
    if (!topicEditor || finishingTopicEdit) return false;
    bool owned = false, inWindow = false;
    for (auto *object = watched; object; object = object->parent()) {
        if (object == topicEditor) { owned = true; break; }
        if (auto *widget = qobject_cast<QWidget *>(object); widget && widget->window() == window())
            inWindow = true;
    }
    if (owned) {
        if (event->type() == QEvent::ShortcutOverride) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Escape) { key->accept(); return true; }
            const QKeySequence pressed(key->key() | int(key->modifiers()));
            auto modifiers = key->modifiers();
            modifiers.setFlag(Qt::KeypadModifier, false);
            const QKeySequence nonKeypad(key->key() | int(modifiers));
            for (const auto &sequence : topicAcceptShortcuts) {
                if (sequence.isEmpty()) continue;
                const QKeySequence firstStroke(sequence[0]);
                // Qt also matches keypad events against bindings without KeypadModifier.
                if (firstStroke == pressed || firstStroke == nonKeypad) {
                    // Leave sequence recognition to Qt, not QPlainTextEdit.
                    key->ignore();
                    return true;
                }
            }
        } else if (event->type() == QEvent::KeyPress && watched == topicEditor &&
                   static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
            finishTopicEdit(false, true);
            return true;
        } else if (event->type() == QEvent::FocusOut && watched == topicEditor) {
            if (static_cast<QFocusEvent *>(event)->reason() == Qt::PopupFocusReason) {
                auto *popup = QApplication::activePopupWidget();
                // Native IME popups need not have a QWidget; text menus are input-owned.
                if (!popup) return false;
                for (QObject *owner = popup; owner; owner = owner->parent())
                    if (owner == topicEditor) return false;
            }
            QPointer<MindMapView> guard(this);
            QPointer<QObject> receiver(watched);
            const bool accepted = finishTopicEdit(true);
            return !accepted || !guard || !receiver;
        }
        return false;
    }
    if (!inWindow && event->type() == QEvent::Shortcut) {
        // QAction shortcuts belong to associated widgets, even without a QObject parent.
        if (auto *action = qobject_cast<QAction *>(watched))
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            for (auto *associated : action->associatedObjects())
#else
            for (auto *associated : action->associatedWidgets())
#endif
                for (QObject *object = associated; object && !inWindow; object = object->parent())
                    if (auto *widget = qobject_cast<QWidget *>(object); widget && widget->window() == window())
                        inWindow = true;
    }
    if (!inWindow) return false;
    if (((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) &&
         watched != viewport()) || event->type() == QEvent::Shortcut ||
        (event->type() == QEvent::Close && watched == window())) {
        QPointer<MindMapView> guard(this);
        QPointer<QObject> receiver(watched);
        // Host shortcuts capture without choosing the host's end-edit policy.
        // Library commands and inline accept shortcuts still explicitly finish.
        const bool accepted = finishTopicEdit(true, false, event->type() == QEvent::Shortcut);
        // A rejected draft also vetoes the original action (especially Close).
        if (!accepted) event->ignore();
        return !accepted || !guard || !receiver;
    }
    return false;
}
void MindMapView::scrollContentsBy(int dx, int dy) {
    clearLinkReconnect();
    clearLinkCreation();
    clearImageResize();
    QGraphicsView::scrollContentsBy(dx, dy);
    updateTopicEditorGeometry();
}
void MindMapView::prepare(NodePresentation &node, bool includeNodeWidget) const {
    QFont textFont = font();
    if (node.style.fontSize > 0) textFont.setPixelSize(qRound(node.style.fontSize));
    textFont.setBold(node.style.bold.value_or(node.treeRoot));
    if (node.style.italic.has_value()) textFont.setItalic(*node.style.italic);
    auto prepareText = [](const QString &value, const QFont &font, qreal maximumWidth) {
        auto text = std::make_unique<QTextDocument>();
        text->setDocumentMargin(0);
        text->setDefaultFont(font);
        QTextOption option;
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        text->setDefaultTextOption(option);
        text->setPlainText(value);
        text->setTextWidth(-1);
        text->setTextWidth(qMin(maximumWidth, qMax(qreal(1), text->idealWidth())));
        return text;
    };
    node.text = prepareText(node.sectionNumber.isEmpty() ? node.topic : node.sectionNumber + node.topic,
                            textFont, 240);
    const QString icons = node.icons.join(QLatin1Char(' '));
    node.iconText = icons.trimmed().isEmpty() ? nullptr : prepareText(icons, textFont, 240);
    const QSizeF textSize = node.text->size();
    const QSizeF iconSize = node.iconText ? node.iconText->size() : QSizeF(0, 0);
    node.iconPosition = node.textPosition = QPointF(12, 8);
    qreal contentWidth = qMax(textSize.width(), iconSize.width());
    if (node.iconText) {
        if (node.icons.size() < 4) {
            node.textPosition.rx() += iconSize.width() + 4;
            contentWidth = iconSize.width() + 4 + textSize.width();
        } else {
            node.textPosition.ry() += iconSize.height() + 4;
        }
    }
    qreal contentBottom = qMax(node.textPosition.y() + textSize.height(),
                              node.iconPosition.y() + iconSize.height());
    if (!node.tags.empty()) {
        QFont tagFont = font();
        tagFont.setWeight(QFont::Normal);
        tagFont.setItalic(false);
        if (tagFont.pixelSize() > 0) tagFont.setPixelSize(qMax(1, qRound(tagFont.pixelSize() * 0.85)));
        else tagFont.setPointSizeF(qMax(qreal(1), tagFont.pointSizeF() * 0.85));
        qreal naturalTagsWidth = 0;
        for (auto &tag : node.tags) {
            tag.text = prepareText(tag.value, tagFont, 240 - 2 * tagHorizontalPadding);
            const QSizeF size = tag.text->size() + QSizeF(2 * tagHorizontalPadding, 2 * tagVerticalPadding);
            tag.rectangle = QRectF(QPointF(), size);
            if (naturalTagsWidth > 0) naturalTagsWidth += tagGap;
            naturalTagsWidth += size.width();
        }
        contentWidth = qMax(contentWidth, qMin(qreal(240), naturalTagsWidth));
        qreal rowTop = contentBottom + topicTagGap, rowWidth = 0, rowHeight = 0;
        for (auto &tag : node.tags) {
            if (rowWidth > 0 && rowWidth + tagGap + tag.rectangle.width() > contentWidth) {
                rowTop += rowHeight + tagGap;
                rowWidth = rowHeight = 0;
            }
            if (rowWidth > 0) rowWidth += tagGap;
            tag.rectangle.moveTopLeft(QPointF(12 + rowWidth, rowTop));
            rowWidth += tag.rectangle.width();
            rowHeight = qMax(rowHeight, tag.rectangle.height());
        }
        contentBottom = rowTop + rowHeight;
    }
    if (node.image && !node.image->url.isEmpty()) {
        node.imageRectangle = QRectF(QPointF(12, contentBottom + 8), imageSize(*node.image, node.imagePixels));
        contentWidth = qMax(contentWidth, node.imageRectangle.width());
        contentBottom = node.imageRectangle.bottom();
    }
    if (includeNodeWidget && node.id == widgetNode && widgetSize.isValid()) {
        node.widgetRectangle = QRectF(QPointF(12, contentBottom + 8), widgetSize);
        contentWidth = qMax(contentWidth, node.widgetRectangle.width());
        contentBottom = node.widgetRectangle.bottom();
    }
    node.rectangle = QRectF(0, 0, qMax(qreal(72), contentWidth + 24 +
                                    (node.hyperlink.isEmpty() ? 0 : nodeControlSize + nodeControlGap) +
                                    (node.hasNote ? nodeControlSize + nodeControlGap : 0)),
                            qMax(qreal(36), contentBottom + 8));
}
std::unique_ptr<PreparedScene> MindMapView::prepareScene(Presentation presentation) const {
    auto prepared = std::make_unique<PreparedScene>();
    for (const auto &node : presentation.nodes) {
        prepared->nodes.insert(node.id);
        if (!node.widgetRectangle.isEmpty()) {
            prepared->widgetNode = node.id;
            prepared->widgetRectangle = node.widgetRectangle.translated(node.rectangle.topLeft());
        }
        if (node.treeRoot && !node.root) prepared->parents.insert(node.id, QString());
    }
    for (const auto &link : presentation.links) prepared->links.insert(link.id);
    for (const auto &edge : presentation.treeEdges) prepared->parents.insert(edge.target, edge.source);
    prepared->rootCenter = presentation.nodes.front().rectangle.center();
    prepared->rootId = presentation.nodes.front().id;
    prepared->scene = buildScene(std::move(presentation), font(), palette(), showTreeEdges);
    return prepared;
}
void MindMapView::install(Presentation presentation, bool resetCamera) {
    install(prepareScene(std::move(presentation)), resetCamera);
}
void MindMapView::install(std::unique_ptr<PreparedScene> prepared, bool resetCamera, bool preserveDraft) {
    auto replacement = std::move(prepared->scene);
    auto parents = std::move(prepared->parents);
    const QPointF rootCenter = prepared->rootCenter;
    const QPointer<MindMapView> widgetGuard(this);
    if (resetCamera || (!widgetNode.isEmpty() && prepared->widgetNode != widgetNode)) retireNodeWidget();
    if (!widgetGuard) return;
    if (resetCamera) {
        cancelNodeWidgetCamera();
        ++gestureGeneration;
        cancelPendingTopicAcceptance();
        sourceEditPending = false;
    }
    selectedNodes.clear();
    suppressNodeDoubleClick = false;
    suppressReconnectMenu = false;
    suppressLinkContextMenu = false;
    panning = Qt::NoButton;
    clearNodeDrag();
    clearLinkEndpointHandles();
    clearLinkCreation();
    clearNodeControls();
    clearImageResize();
    clearNodeLinkPress();
    clearNoteEditPress();
    clearNodeClickPress();
    QGraphicsTextItem *replacementLabel = topicEditor ? findTopicLabel(replacement.get(), editedId, editedKind) : nullptr;
    QPointF center = sceneCenter(*this, viewport()->size());
    if (topicEditor && (!finishingTopicEdit || resetCamera)) {
        if (resetCamera || !replacementLabel || (!preserveDraft && semanticTopic(replacementLabel) != originalTopic)) {
            QPointer<MindMapView> guard(this);
            finishTopicEdit(false);
            if (!guard) return;
        } else {
            if (preserveDraft) originalTopic = semanticTopic(replacementLabel);
            topicLabel.clear();
            topicLabel = replacementLabel;
            topicLabelVisible = topicLabel->isVisible();
            topicLabel->hide();
            topicEditor->setFont(topicLabel->font());
            topicEditor->setPalette(palette());
        }
    }
    const bool restoreWidgetFocus = nodeWidgetHasFocus() ||
        (!topicEditor && !QApplication::activePopupWidget() && scene() && isWidgetItem(scene()->focusItem()) &&
         (!window()->isActiveWindow() || QApplication::focusWidget() == this || QApplication::focusWidget() == viewport()));
    const QPointer<QWidget> focusedChild = restoreWidgetFocus && embeddedWidget ? embeddedWidget->focusWidget() : nullptr;
    const QPointer<QWidget> previousFocus = QApplication::focusWidget();
    detachNodeWidget();
    if (!widgetGuard) return;
    auto *old = scene();
    nodeParents = std::move(parents);
    replacement->setParent(this);
    setScene(replacement.release());
    delete old;
    if (!widgetGuard) return;
    if (!resetCamera && widgetAnchorPosition) {
        for (auto *item : scene()->items()) {
            if (const auto *node = dynamic_cast<NodeItem *>(item); node && node->id == widgetAnchorNode) {
                center += node->label->scenePos() - *widgetAnchorPosition;
                break;
            }
        }
    }
    widgetAnchorNode.clear();
    widgetAnchorPosition.reset();
    connect(scene(), &QGraphicsScene::focusItemChanged, this, [this] { emit nodeWidgetFocusChanged(); });
    if (widgetProxy && prepared->widgetNode == widgetNode && !prepared->widgetRectangle.isEmpty()) {
        scene()->addItem(widgetProxy);
        widgetProxy->setGeometry(prepared->widgetRectangle);
        if (!widgetGuard) return;
        if (widgetProxy) widgetProxy->show();
        if (!widgetGuard) return;
        if (restoreWidgetFocus && focusedChild && embeddedWidget && ownsNodeWidgetObject(focusedChild))
            focusedChild->setFocus(Qt::OtherFocusReason);
        else if (!restoreWidgetFocus && widgetProxy) {
            widgetProxy->clearFocus();
            if (previousFocus && QApplication::focusWidget() != previousFocus)
                previousFocus->setFocus(Qt::OtherFocusReason);
        }
        if (!widgetGuard) return;
    }
    const bool cameraChanged = resetCamera && (isZoomFit() || !qFuzzyCompare(transform().m11(), qreal(1)));
    if (resetCamera) {
        pendingFit = false;
        pendingCenter = rootCenter;
        currentZoomMode = ZoomMode::Custom;
        resetTransform();
    } else if (pendingCenter) {
        pendingCenter = rootCenter;
    }
    preserveCenter(resetCamera ? rootCenter : center);
    updateTopicEditorGeometry();
    schedulePendingCamera();
    if (pointerPosition && viewport()->rect().contains(*pointerPosition)) {
        // The replacement scene needs its own hover owner even if the pointer has not moved.
        QMouseEvent hover(QEvent::MouseMove, QPointF(*pointerPosition),
                          QPointF(viewport()->mapToGlobal(*pointerPosition)),
                          Qt::NoButton, Qt::NoButton, QApplication::keyboardModifiers());
        QGraphicsView::mouseMoveEvent(&hover);
    }
    if (cameraChanged) emit zoomChanged(1.0, false);
}
void MindMapView::renderHtmlMap(Presentation presentation, HtmlMap &map) const {
    map.palette = palette();
    auto detached = buildScene(std::move(presentation), font(), map.palette, showTreeEdges, &map);
    map.bounds = detached->sceneRect();
    if (!std::isfinite(map.bounds.x()) || !std::isfinite(map.bounds.y()) ||
        !std::isfinite(map.bounds.width()) || !std::isfinite(map.bounds.height()) ||
        map.bounds.width() <= 0 || map.bounds.height() <= 0)
        throw std::runtime_error("Invalid map bounds for HTML export");
}
void MindMapView::renderMap(Presentation presentation, QPainter &painter, const QRectF &target) const {
    auto detached = buildScene(std::move(presentation), font(), palette(), showTreeEdges);
    const auto bounds = detached->sceneRect();
    if (!std::isfinite(bounds.x()) || !std::isfinite(bounds.y()) ||
        !std::isfinite(bounds.width()) || !std::isfinite(bounds.height()) ||
        bounds.width() <= 0 || bounds.height() <= 0)
        throw std::runtime_error("Invalid map bounds for rendering");
    const auto size = bounds.size().scaled(target.size(), Qt::KeepAspectRatio);
    const QRectF fitted(target.center() - QPointF(size.width() / 2, size.height() / 2), size);
    painter.save();
    const auto restore = qScopeGuard([&painter] { painter.restore(); });
    painter.setClipRect(target, Qt::IntersectClip);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                           QPainter::SmoothPixmapTransform);
    painter.fillRect(fitted, palette().brush(QPalette::Base));
    detached->render(&painter, fitted, bounds, Qt::IgnoreAspectRatio);
}
void MindMapView::showError(const QString &message) {
    const QPointer<MindMapView> widgetGuard(this);
    retireNodeWidget();
    if (!widgetGuard) return;
    ++gestureGeneration;
    selectedNodes.clear();
    suppressNodeDoubleClick = false;
    suppressReconnectMenu = false;
    suppressLinkContextMenu = false;
    panning = Qt::NoButton;
    clearLinkEndpointHandles();
    clearLinkCreation();
    clearNodeControls();
    clearImageResize();
    clearNodeLinkPress();
    clearNoteEditPress();
    clearNodeClickPress();
    QPointer<MindMapView> guard(this);
    finishTopicEdit(false);
    if (!guard) return;
    clearNodeDrag();
    nodeParents.clear();
    auto *replacement = new QGraphicsScene(this);
    auto *text = replacement->addText(tr("Drawing unavailable\n%1").arg(message), font());
    text->setDefaultTextColor(palette().color(QPalette::Text));
    auto *old = scene();
    setScene(replacement);
    delete old;
    fitContents();
}
void MindMapView::clearNodeControls() {
    delete linkCreationHandle;
    linkCreationHandle = nullptr;
    nodeControlNode = nullptr;
}
QGraphicsItem *MindMapView::nodeControlOwner(const QGraphicsItem *handle) const {
    if (!handle || handle != linkCreationHandle ||
        handle->scene() != scene() || !nodeControlNode || nodeControlNode->scene() != scene()) return nullptr;
    return nodeControlNode;
}
void MindMapView::setSelection(const QStringList &nodes, const QString &link) {
    const QString selectedLink = link;
    selectedNodes = selectedLink.isEmpty() ? QSet<QString>(nodes.cbegin(), nodes.cend()) : QSet<QString>();
    const QString selectedNode = selectedNodes.size() == 1 ? *selectedNodes.cbegin() : QString();
    if (widgetRevealNode != selectedNode) widgetRevealNode.clear();
    if (!widgetNode.isEmpty() && widgetNode != selectedNode) {
        const QPointer<MindMapView> guard(this);
        retireNodeWidget();
        if (!guard) return;
    }
    clearLinkEndpointHandles();
    if (selectedNode != linkSourceId || !selectedLink.isEmpty()) clearLinkCreation();
    if (selectedNode != resizedNodeId || !selectedLink.isEmpty()) clearImageResize();
    if (selectedNode != draggedNodeId || !selectedLink.isEmpty()) clearNodeDrag();
    if (selectedNode != pressedLinkNodeId || !selectedLink.isEmpty()) clearNodeLinkPress();
    if (selectedNode != pressedNoteNodeId || !selectedLink.isEmpty()) clearNoteEditPress();
    if (selectedNode != pressedNodeId || !selectedLink.isEmpty()) clearNodeClickPress();
    if (topicEditor && !finishingTopicEdit && (editedKind == TopicKind::Node ? selectedNode != editedId || !selectedLink.isEmpty()
                                                    : selectedLink != editedId || !selectedNode.isEmpty())) {
        QPointer<MindMapView> guard(this);
        finishTopicEdit(false);
        if (!guard) return;
    }
    if (nodeControlNode && (readOnly || basicMode || selectedNode.isEmpty() || !selectedLink.isEmpty() ||
        nodeControlNode->scene() != scene() || static_cast<NodeItem *>(nodeControlNode)->id != selectedNode))
        clearNodeControls();
    LinkItem *selectedLinkItem = nullptr;
    for (auto *item : scene()->items()) {
        if (auto *n = dynamic_cast<NodeItem *>(item)) {
            // Only the live scene gets editing controls; detached exports keep shared geometry.
            if (n->hasNote && !n->noteItem) {
                n->noteItem = new NoteEditHandle(palette().color(QPalette::Text), n);
                n->noteItem->setPos(n->rect.right() - 12 - nodeControlSize -
                    (n->hyperlink.isEmpty() ? 0 : nodeControlSize + nodeControlGap),
                    n->rect.center().y() - nodeControlSize / 2);
            }
            if (n->noteItem) n->noteItem->setCursor(readOnly || basicMode ? Qt::ArrowCursor : Qt::PointingHandCursor);
            const bool selected = selectedNodes.contains(n->id);
            n->setSelected(selected);
            n->update();
            // itemChange enables image handles for every selected item; groups cannot resize.
            if (n->imageItem && n->imageItem->handle)
                n->imageItem->handle->setVisible(!readOnly && !basicMode && selected && selectedNodes.size() == 1);
            if (!readOnly && !basicMode && selected && selectedNodes.size() == 1) {
                nodeControlNode = n;
                const QPointF anchor = n->rect.topRight();
                if (!linkCreationHandle) {
                    linkCreationHandle = new LinkCreationHandle(palette());
                    scene()->addItem(linkCreationHandle);
                }
                linkCreationHandle->setPos(n->mapToScene(anchor + QPointF(-nodeControlSize, -nodeControlGap)));
            }
        } else if (auto *l = dynamic_cast<LinkItem *>(item)) {
            l->setSelected(l->id == selectedLink);
            if (l->isSelected() && l->isVisible()) selectedLinkItem = l;
        }
    }
    if (!readOnly && !sourceOutlineMode && selectedLinkItem) {
        for (int i = 0; i < 2; ++i) {
            linkEndpointHandles[i] = new LinkEndpointHandle(selectedLinkItem, i == 0, palette());
            scene()->addItem(linkEndpointHandles[i]);
        }
    }
}
std::optional<QPoint> MindMapView::nodePopupPosition(const QString &id) const {
    const auto *node = static_cast<NodeItem *>(nodeControlOwner(linkCreationHandle));
    if (!node || node->id != id || !node->isVisible()) return {};
    return viewport()->mapToGlobal(mapFromScene(node->mapToScene(node->rect.bottomLeft())) + QPoint(0, 4));
}
void MindMapView::ensureNodeVisible(const QString &id, const QRect &occlusion) {
    if (id.isEmpty() || !isVisible()) return;
    cancelNodeWidgetCamera();
    if (!pointerSelection && !embeddedWidget && selectedNodes.size() == 1 && selectedNodes.contains(id)) {
        // Selection may precede its queued factory. Finish this reveal only after
        // adoption, unless a later camera action or selection supersedes it.
        widgetRevealNode = id;
        widgetRevealOcclusion = occlusion;
    }
    for (auto *item : scene()->items()) {
        if (auto *node = dynamic_cast<NodeItem *>(item); node && node->id == id) {
            const QRectF nodeBounds = node->sceneBoundingRect();
            QRectF bounds = nodeBounds;
            if (nodeControlOwner(linkCreationHandle) == node) {
                const QRect deviceBounds = linkCreationHandle->deviceTransform(viewportTransform())
                    .mapRect(linkCreationHandle->boundingRect()).toAlignedRect();
                bounds = bounds.united(mapToScene(deviceBounds).boundingRect());
            }
            if (bounds != nodeBounds) {
                setSceneRect(sceneRect().united(bounds));
                // Keep the node visible when it and the controls cannot fit together.
                const QRect mapped = mapFromScene(bounds).boundingRect();
                if (mapped.width() > viewport()->width()) {
                    bounds.setLeft(nodeBounds.left()); bounds.setRight(nodeBounds.right());
                }
                if (mapped.height() > viewport()->height()) {
                    bounds.setTop(nodeBounds.top()); bounds.setBottom(nodeBounds.bottom());
                }
            }
            ensureVisible(bounds, 0, 0);
            const QRectF viewportRect(viewport()->rect());
            QRectF obstruction = QRectF(occlusion).intersected(viewportRect);
            if (obstruction.isEmpty()) return;
            obstruction = obstruction.adjusted(-8, -8, 8, 8).intersected(viewportRect);
            if (obstruction.isEmpty()) return;

            // Re-map after the ordinary reveal, including the link-creation handle.
            const QRectF mappedNode = viewportTransform().mapRect(nodeBounds);
            QRectF envelope = mappedNode;
            if (nodeControlOwner(linkCreationHandle) == node)
                envelope = envelope.united(linkCreationHandle->deviceTransform(viewportTransform())
                    .mapRect(linkCreationHandle->boundingRect()));
            if (viewportRect.contains(envelope) && !envelope.intersects(obstruction)) return;
            const QRectF candidates[] = {
                {viewportRect.left(), viewportRect.top(), obstruction.left() - viewportRect.left(), viewportRect.height()},
                {viewportRect.left(), obstruction.bottom(), viewportRect.width(), viewportRect.bottom() - obstruction.bottom()},
                {obstruction.right(), viewportRect.top(), viewportRect.right() - obstruction.right(), viewportRect.height()},
                {viewportRect.left(), viewportRect.top(), viewportRect.width(), obstruction.top() - viewportRect.top()}
            };
            auto translation = [](const QRectF &target, const QRectF &clear) {
                auto axis = [](qreal start, qreal end) { return std::clamp(qreal(0), std::min(start, end), std::max(start, end)); };
                return QPointF(axis(clear.left() - target.left(), clear.right() - target.right()),
                               axis(clear.top() - target.top(), clear.bottom() - target.bottom()));
            };
            QPointF movement;
            auto choose = [&](const QRectF &target, bool requireFit) {
                bool found = false;
                qreal bestArea = -1, bestDistance = 0;
                for (const QRectF &clear : candidates) {
                    if (clear.isEmpty()) continue;
                    if (requireFit && (target.width() > clear.width() || target.height() > clear.height())) continue;
                    const QPointF delta = translation(target, clear);
                    const qreal area = std::min(target.width(), clear.width()) * std::min(target.height(), clear.height());
                    const qreal distance = QPointF::dotProduct(delta, delta);
                    if (!found || area > bestArea || (area == bestArea && distance < bestDistance)) {
                        found = true;
                        bestArea = area;
                        bestDistance = distance;
                        movement = delta;
                    }
                }
                return found;
            };
            if (!choose(envelope, true) && !choose(mappedNode, true) && !choose(mappedNode, false)) return;
            if (movement.isNull()) return;
            // Integer scrollbars must not round a fitting node back into the padded panel.
            auto outward = [](qreal delta) { return delta < 0 ? std::floor(delta) : std::ceil(delta); };
            movement = QPointF(outward(movement.x()), outward(movement.y()));
            const QTransform inverse = viewportTransform().inverted();
            const QPointF sceneDelta = inverse.map(movement) - inverse.map(QPointF());
            preserveCenter(sceneCenter(*this, viewport()->size()) - sceneDelta);
            updateTopicEditorGeometry();
            return;
        }
    }
}
void MindMapView::ensureLinkVisible(const QString &id) {
    if (id.isEmpty() || !isVisible()) return;
    cancelNodeWidgetCamera();
    for (auto *item : scene()->items()) {
        if (auto *link = dynamic_cast<LinkItem *>(item); link && link->id == id) {
            // Find reveals the topic rather than an arbitrarily large path's
            // endpoint; scrolling never changes the current zoom.
            const QRectF bounds = link->label && !link->label->toPlainText().isEmpty()
                ? link->label->sceneBoundingRect() : link->sceneBoundingRect();
            ensureVisible(bounds, 0, 0);
            return;
        }
    }
}
void MindMapView::centerNode(const QString &id) {
    if (id.isEmpty() || !isVisible()) return;
    cancelNodeWidgetCamera();
    if (!pointerSelection && !embeddedWidget && selectedNodes.size() == 1 && selectedNodes.contains(id)) {
        widgetRevealNode = id;
        centerWidgetReveal = true;
    }
    for (auto *item : scene()->items()) {
        if (auto *node = dynamic_cast<NodeItem *>(item); node && node->id == id) {
            pendingFit = false;
            pendingCenter.reset();
            preserveCenter(node->sceneBoundingRect().center());
            updateTopicEditorGeometry();
            return;
        }
    }
}
void MindMapView::fitContents() { fit(ZoomMode::Page); }
void MindMapView::fitWidth() { fit(ZoomMode::Width); }
void MindMapView::fit(ZoomMode mode) {
    if (!scene()) return;
    const QRectF bounds = scene()->sceneRect();
    if (!std::isfinite(bounds.x()) || !std::isfinite(bounds.y()) ||
        !std::isfinite(bounds.width()) || !std::isfinite(bounds.height()) ||
        bounds.width() <= 0 || bounds.height() <= 0) return;
    // Match fitInView's two-pixel margin without using height to constrain Width.
    const bool deferred = !isVisible() || viewport()->width() <= 4 || viewport()->height() <= 4;
    qreal widthScale = 1;
    if (!deferred && mode == ZoomMode::Width) {
        widthScale = (viewport()->width() - 4) / bounds.width();
        if (!std::isfinite(widthScale) || widthScale <= 0) return;
    }
    clearLinkReconnect();
    clearLinkCreation();
    clearImageResize();
    const ZoomMode previousMode = currentZoomMode;
    pendingCenter.reset();
    currentZoomMode = mode;
    widgetFitActive = true;
    widgetRevealNode.clear();
    pendingFit = deferred;
    if (deferred) {
        if (previousMode != mode) emit zoomChanged(transform().m11(), true);
        return;
    }
    const qreal previous = transform().m11();
    setSceneRect(bounds);
    if (mode == ZoomMode::Width) {
        setTransform(QTransform::fromScale(widthScale, widthScale));
        centerOn(bounds.center());
    } else {
        fitInView(bounds, Qt::KeepAspectRatio);
    }
    updateTopicEditorGeometry();
    if (previousMode != mode || !qFuzzyCompare(previous, transform().m11()))
        emit zoomChanged(transform().m11(), true);
}
void MindMapView::zoom(qreal factor) {
    cancelNodeWidgetCamera();
    clearLinkReconnect();
    clearLinkCreation();
    clearImageResize();
    pendingFit = false;
    pendingCenter.reset();
    const QPointF center = sceneCenter(*this, viewport()->size());
    const qreal current = transform().m11();
    const qreal target = std::clamp(current * factor, qreal(0.1), qreal(4));
    scale(target / current, target / current);
    preserveCenter(center);
    updateTopicEditorGeometry();
    const bool wasFit = isZoomFit();
    currentZoomMode = ZoomMode::Custom;
    if (wasFit || !qFuzzyCompare(current, transform().m11())) emit zoomChanged(transform().m11(), false);
}
void MindMapView::scrollSteps(int horizontal, int vertical) {
    cancelNodeWidgetCamera();
    const QPointer<MindMapView> guard(this);
    auto scroll = [&guard](QScrollBar *bar, int steps) {
        const auto action = steps < 0 ? QAbstractSlider::SliderSingleStepSub : QAbstractSlider::SliderSingleStepAdd;
        for (qint64 remaining = steps < 0 ? -qint64(steps) : qint64(steps); remaining > 0; --remaining) {
            const int before = bar->value();
            bar->triggerAction(action);
            if (!guard || bar->value() == before) break;
        }
    };
    scroll(horizontalScrollBar(), horizontal);
    if (guard) scroll(verticalScrollBar(), vertical);
}
void MindMapView::resetZoom() {
    cancelNodeWidgetCamera();
    clearLinkReconnect();
    clearLinkCreation();
    clearImageResize();
    pendingFit = false;
    pendingCenter.reset();
    const QPointF center = sceneCenter(*this, viewport()->size());
    const qreal previous = transform().m11();
    resetTransform(); preserveCenter(center);
    updateTopicEditorGeometry();
    const bool wasFit = isZoomFit();
    currentZoomMode = ZoomMode::Custom;
    if (wasFit || !qFuzzyCompare(previous, transform().m11())) emit zoomChanged(transform().m11(), false);
}
MindMapView::NodeLink MindMapView::nodeLinkAt(const QPoint &position) const {
    if (selectedNodes.size() > 1) return {};
    if (auto *indicator = dynamic_cast<NodeLinkItem *>(itemAt(position))) {
        const auto *node = static_cast<NodeItem *>(indicator->parentItem());
        return {node->id, node->hyperlink};
    }
    return {};
}
QString MindMapView::nodeImageAt(const QPoint &position) const {
    if (!isEnabled() || selectedNodes.size() > 1) return {};
    // Only the image itself, including placeholders; never ascend from its handle.
    if (auto *image = dynamic_cast<NodeImageItem *>(itemAt(position)))
        return static_cast<NodeItem *>(image->parentItem())->id;
    return {};
}
QGraphicsItem *MindMapView::targetAt(const QPoint &position) const {
    for (auto *item = itemAt(position); item; item = item->parentItem()) {
        if (auto *node = nodeControlOwner(item)) return node;
        if (auto *handle = dynamic_cast<LinkEndpointHandle *>(item)) return handle->link;
        if (dynamic_cast<NodeItem *>(item) || dynamic_cast<LinkItem *>(item)) return item;
    }
    return nullptr;
}
QString MindMapView::dropTargetAt(const QPoint &position) const {
    if (!viewport()->rect().contains(position) || !nodeParents.contains(draggedNodeId)) return {};
    auto *node = dynamic_cast<NodeItem *>(targetAt(position));
    if (!node || node->id == nodeParents.value(draggedNodeId)) return {};
    for (QString id = node->id; !id.isEmpty(); id = nodeParents.value(id))
        if (id == draggedNodeId) return {};
    return node->id;
}
void MindMapView::setDropTarget(const QString &id) {
    if (dropTargetId == id) return;
    dropTargetId = id;
    for (auto *item : scene()->items()) {
        if (auto *node = dynamic_cast<NodeItem *>(item)) {
            const bool target = node->id == id;
            if (node->dropTarget != target) {
                node->dropTarget = target;
                node->update();
            }
        }
    }
}
void MindMapView::clearNodeDrag() {
    if (draggedNodeId.isEmpty()) return;
    setDropTarget({});
    draggedNodeId.clear();
    nodeDragging = false;
    updatePanCursor(viewport()->mapFromGlobal(QCursor::pos()));
}
void MindMapView::updatePanCursor(const QPoint &position) {
    if (nodeWidgetAt(position)) { viewport()->unsetCursor(); return; }
    if (!reconnectedLinkId.isEmpty()) viewport()->setCursor(reconnectDragging && dropTargetId.isEmpty() ? Qt::ForbiddenCursor : Qt::ClosedHandCursor);
    else if (dynamic_cast<LinkEndpointHandle *>(itemAt(position))) viewport()->setCursor(Qt::OpenHandCursor);
    else if (!linkSourceId.isEmpty()) viewport()->setCursor(linkCreating && dropTargetId.isEmpty() ? Qt::ForbiddenCursor : Qt::CrossCursor);
    else if (panning != Qt::NoButton) viewport()->setCursor(Qt::ClosedHandCursor);
    else if (dynamic_cast<LinkCreationHandle *>(itemAt(position))) viewport()->setCursor(Qt::CrossCursor);
    else if (!resizedNodeId.isEmpty() || dynamic_cast<ImageResizeHandle *>(itemAt(position))) viewport()->setCursor(Qt::SizeFDiagCursor);
    else if (nodeDragging) viewport()->setCursor(dropTargetId.isEmpty() ? Qt::ForbiddenCursor : Qt::DragMoveCursor);
    else if (selectedNodes.size() <= 1 && (dynamic_cast<NodeLinkItem *>(itemAt(position)) ||
             (!readOnly && !basicMode && dynamic_cast<NoteEditHandle *>(itemAt(position))))) viewport()->setCursor(Qt::PointingHandCursor);
    else if (!targetAt(position)) viewport()->setCursor(Qt::OpenHandCursor);
    else viewport()->unsetCursor();
}
QString MindMapView::nodeBodyAt(const QPoint &position) const {
    if (!viewport()->rect().contains(position)) return {};
    const auto *hit = itemAt(position);
    const auto *node = dynamic_cast<const NodeItem *>(hit);
    if (!node && hit) node = dynamic_cast<const NodeItem *>(hit->parentItem());
    if (!node || !node->isVisible() || !node->isEnabled()) return {};
    const QPointF local = node->mapFromScene(mapToScene(position));
    if (node->hasChildren && node->affordance().contains(local)) return {};
    if (hit == node->label || (hit == node &&
        std::none_of(node->tagRectangles.begin(), node->tagRectangles.end(),
            [&](const QRectF &rectangle) { return rectangle.contains(local); }))) return node->id;
    return {};
}
bool MindMapView::pick(QMouseEvent *event, bool activate) {
    if (activate && selectedNodes.size() > 1) return false;
    enum class Target { Empty, Node, Link, Expansion };
    Target target = Target::Empty;
    QString id;
    bool expanded = false, topicHit = false;
    {
        auto *item = targetAt(event->pos());
        if (auto *node = dynamic_cast<NodeItem *>(item)) {
            id = node->id;
            expanded = !node->expanded;
            const QPointF position = node->mapFromScene(mapToScene(event->pos()));
            const bool toggle = node->hasChildren && node->affordance().contains(position);
            if (!toggle) topicHit = nodeBodyAt(event->pos()) == id;
            target = toggle && !activate ? Target::Expansion : Target::Node;
        } else if (auto *link = dynamic_cast<LinkItem *>(item)) {
            id = link->id;
            target = Target::Link;
        }
    }
    // No scene pointers or old-coordinate hit tests survive the synchronous rename.
    QPointer<MindMapView> guard(this);
    const quint64 generation = gestureGeneration;
    if (!finishTopicEdit(true) || !guard || generation != gestureGeneration) return false;
    cancelNodeWidgetCamera();
    focusCanvas(Qt::MouseFocusReason);
    if (!guard || generation != gestureGeneration || !isEnabled() || !isVisible()) return false;
    if (activate && selectedNodes.size() > 1) return false;
    switch (target) {
    case Target::Node:
        emit nodePicked(id);
        if (!guard || generation != gestureGeneration) return false;
        if (!readOnly && !activate && selectedNodes.size() <= 1 && event->button() == Qt::LeftButton && nodeParents.contains(id)) {
            draggedNodeId = id;
            dragPressPosition = event->pos();
        }
        if (!activate && topicHit) beginNodeClickPress(id, event, generation);
        if (activate && topicHit && selectedNodes.size() == 1 && selectedNodes.contains(id) &&
            (!nonBodyClickPosition ||
             (event->pos() - *nonBodyClickPosition).manhattanLength() >= QApplication::startDragDistance())) {
            clearNodeClickPress();
            clearNodeDrag();
            emit nodeDoubleClicked(id);
        }
        break;
    case Target::Link:
        emit linkPicked(id);
        if (!guard || generation != gestureGeneration) return false;
        if (activate && selectedNodes.size() <= 1) emit editRequested();
        break;
    case Target::Expansion:
        if (selectedNodes.size() <= 1) emit expansionRequested(id, expanded);
        break;
    case Target::Empty: emit emptyPicked(); break;
    }
    return target == Target::Empty;
}
void MindMapView::mousePressEvent(QMouseEvent *event) {
    const QPointer<MindMapView> pointerGuard(this);
    const bool previousPointerSelection = pointerSelection;
    pointerSelection = true;
    const auto restorePointerSelection = qScopeGuard([pointerGuard, previousPointerSelection] {
        if (pointerGuard) pointerGuard->pointerSelection = previousPointerSelection;
    });
    if (noteEditPressActive) {
        event->accept();
        return;
    }
    nonBodyClickPosition.reset();
    if (event->button() == Qt::LeftButton &&
        (event->modifiers() != Qt::NoModifier || nodeBodyAt(event->pos()).isEmpty()))
        nonBodyClickPosition = event->pos();
    const bool group = selectedNodes.size() > 1;
    const bool toggle = event->button() == Qt::LeftButton &&
        (event->modifiers().testFlag(Qt::ShiftModifier) || event->modifiers().testFlag(Qt::ControlModifier));
    // Native double-clicks replace the second press, so retain this across the first release.
    suppressNodeDoubleClick = event->button() == Qt::LeftButton && group;
    if (panning == Qt::NoButton && (toggle ||
        (group && (event->button() == Qt::LeftButton || event->button() == Qt::RightButton)))) {
        QString id;
        if (auto *node = dynamic_cast<NodeItem *>(targetAt(event->pos()))) id = node->id;
        if (!id.isEmpty()) {
            if (toggle) suppressNodeDoubleClick = true;
            const QString bodyId = nodeBodyAt(event->pos());
            const quint64 generation = gestureGeneration;
            const bool preserveGroup = event->button() == Qt::RightButton && selectedNodes.contains(id);
            clearLinkReconnect();
            clearLinkCreation();
            clearImageResize();
            clearNodeLinkPress();
            clearNoteEditPress();
            clearNodeDrag();
            suppressReconnectMenu = false;
            suppressLinkContextMenu = false;
            event->accept();
            QPointer<MindMapView> guard(this);
            if (!finishTopicEdit(true) || !guard) return;
            focusCanvas(Qt::MouseFocusReason);
            if (!guard) return;
            // This press only changes selection, including hits on nested mutation affordances.
            if (toggle) emit nodeSelectionToggled(id);
            else if (!preserveGroup) emit nodePicked(id);
            if (guard && !toggle && !preserveGroup) beginNodeClickPress(bodyId, event, generation);
            return;
        }
    }
    if (!reconnectedLinkId.isEmpty()) {
        if (event->button() == Qt::RightButton) {
            clearLinkReconnect();
            suppressReconnectMenu = true;
        }
        event->accept();
        return;
    }
    suppressReconnectMenu = false;
    if (event->button() == Qt::LeftButton && panning == Qt::NoButton && linkSourceId.isEmpty() &&
        resizedNodeId.isEmpty() && draggedNodeId.isEmpty() && pressedLinkNodeId.isEmpty() && !noteEditPressActive) {
        QString id, original;
        bool source = false;
        {
            if (auto *handle = dynamic_cast<LinkEndpointHandle *>(itemAt(event->pos()))) {
                id = handle->link->id;
                source = handle->source;
                original = source ? handle->link->source : handle->link->target;
            }
        }
        if (!id.isEmpty()) {
            const QPoint position = event->pos();
            event->accept();
            QPointer<MindMapView> guard(this);
            if (!finishTopicEdit(true) || !guard) return;
            focusCanvas(Qt::MouseFocusReason);
            if (!guard) return;
            // The inline commit may replace the scene; retain only semantic identity.
            auto *handle = static_cast<LinkEndpointHandle *>(linkEndpointHandles[source ? 0 : 1]);
            if (handle && handle->isVisible() && handle->link->isSelected() && handle->link->id == id &&
                (source ? handle->link->source : handle->link->target) == original) {
                reconnectedLinkId = id;
                originalEndpointId = original;
                reconnectSource = source;
                reconnectDragging = false;
                reconnectPressPosition = position;
                reconnectOriginalPosition = handle->pos();
                reconnectFixedPosition = linkEndpointHandles[source ? 1 : 0]->pos();
            }
            updatePanCursor(position);
            return;
        }
    }
    if (!linkSourceId.isEmpty()) {
        if (event->button() == Qt::RightButton) {
            clearLinkCreation();
            // Some platforms deliver the context menu only after right release.
            suppressLinkContextMenu = true;
        }
        event->accept();
        return;
    }
    suppressLinkContextMenu = false;
    if (!readOnly && !basicMode && event->button() == Qt::LeftButton && panning == Qt::NoButton &&
        resizedNodeId.isEmpty() && draggedNodeId.isEmpty() && pressedLinkNodeId.isEmpty() && !noteEditPressActive) {
        QString source;
        {
            if (auto *handle = dynamic_cast<LinkCreationHandle *>(itemAt(event->pos()))) {
                auto *node = static_cast<NodeItem *>(nodeControlOwner(handle));
                if (node && node->isSelected() && node->isVisible()) source = node->id;
            }
        }
        if (!source.isEmpty()) {
            const QPoint position = event->pos();
            event->accept();
            QPointer<MindMapView> guard(this);
            if (!finishTopicEdit(true) || !guard) return;
            focusCanvas(Qt::MouseFocusReason);
            if (!guard || readOnly || basicMode) return;
            // Draft commit may rebuild the scene; reacquire the selected source by ID.
            if (auto *node = static_cast<NodeItem *>(nodeControlOwner(linkCreationHandle));
                node && node->id == source && node->isSelected() && node->isVisible() && linkCreationHandle->isVisible()) {
                linkSourceId = source;
                linkCreationPressPosition = position;
                linkPreviewStart = node->mapToScene(node->rect.topRight());
                linkPreviewEnd = mapToScene(position);
                linkCreating = false;
            }
            updatePanCursor(position);
            return;
        }
    }
    if (!resizedNodeId.isEmpty()) {
        if (event->button() == Qt::RightButton) clearImageResize();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && panning == Qt::NoButton &&
        draggedNodeId.isEmpty() && pressedLinkNodeId.isEmpty() && !noteEditPressActive) {
        QString id, url;
        QSizeF original;
        {
            if (auto *handle = dynamic_cast<ImageResizeHandle *>(itemAt(event->pos()))) {
                auto *node = static_cast<NodeItem *>(handle->parentItem()->parentItem());
                if (node->isSelected() && node->image) {
                    id = node->id;
                    url = node->image->url;
                    original = QSizeF(node->image->width, node->image->height);
                }
            }
        }
        if (!id.isEmpty()) {
            event->accept();
            QPointer<MindMapView> alive(this);
            if (!finishTopicEdit(true) || !alive) return;
            focusCanvas(Qt::MouseFocusReason);
            if (!alive) return;
            // Reacquire by semantic identity, never an old pointer or hit coordinate.
            for (auto *item : scene()->items()) {
                auto *node = dynamic_cast<NodeItem *>(item);
                if (!node || node->id != id || !node->isSelected() || !node->image ||
                    node->image->url != url || QSizeF(node->image->width, node->image->height) != original ||
                    node->imageItem == nullptr || !node->imageItem->handle || !node->imageItem->handle->isVisible()) continue;
                resizedNodeId = id;
                resizedImageUrl = url;
                originalImageSize = original;
                resizedImageItem = node->imageItem;
                initialImageRectangle = node->imageItem->boundingRect();
                resizedImageSize = initialImageRectangle.size();
                imagePressPosition = event->pos();
                imagePressScenePosition = mapToScene(imagePressPosition);
                imageResizeDragging = false;
                break;
            }
            updatePanCursor(event->pos());
            return;
        }
    }
    if (panning != Qt::NoButton || !draggedNodeId.isEmpty() || !pressedLinkNodeId.isEmpty() || noteEditPressActive) {
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        QString id;
        {
            if (auto *handle = dynamic_cast<NoteEditHandle *>(itemAt(event->pos()))) {
                event->accept();
                if (!isEnabled() || readOnly || basicMode) return;
                auto *node = static_cast<NodeItem *>(handle->parentItem());
                if (node->isVisible()) id = node->id;
            }
        }
        if (!id.isEmpty()) {
            const QPoint position = event->pos();
            event->accept();
            const QPointer<MindMapView> guard(this);
            const quint64 generation = gestureGeneration;
            const QString selection = selectedNodes.isEmpty() ? QString() : *selectedNodes.cbegin();
            if (!finishTopicEdit(true) || !guard || generation != gestureGeneration) return;
            focusCanvas(Qt::MouseFocusReason);
            if (!guard || generation != gestureGeneration) return;
            // The commit may replace every item; only the captured identity survives it.
            if (!isEnabled() || readOnly || basicMode || selectedNodes.size() > 1 ||
                (selectedNodes.isEmpty() ? !selection.isEmpty() : *selectedNodes.cbegin() != selection)) return;
            if (!selectedNodes.contains(id)) {
                emit nodePicked(id);
                if (!guard || generation != gestureGeneration) return;
            }
            if (isEnabled() && !readOnly && !basicMode && selectedNodes.size() == 1 && selectedNodes.contains(id)) {
                for (auto *item : scene()->items()) {
                    auto *node = dynamic_cast<NodeItem *>(item);
                    if (!node || node->id != id || !node->isVisible() || !node->noteItem) continue;
                    pressedNoteNodeId = id;
                    notePressPosition = position;
                    noteEditPressActive = true;
                    break;
                }
            }
            updatePanCursor(position);
            return;
        }
    }
    if (event->button() != Qt::MiddleButton) {
        QString id, url;
        {
            if (auto *indicator = dynamic_cast<NodeLinkItem *>(itemAt(event->pos()))) {
                auto *node = static_cast<NodeItem *>(indicator->parentItem());
                id = node->id;
                url = node->hyperlink;
            }
        }
        if (!url.isEmpty()) {
            const QPoint position = event->pos();
            event->accept();
            // Let the context-menu handler snapshot the hit before a commit moves it.
            if (event->button() == Qt::RightButton) return;
            // Committing can rebuild the scene; keep only values from the original hit.
            QPointer<MindMapView> guard(this);
            if (!finishTopicEdit(true) || !guard) return;
            focusCanvas(Qt::MouseFocusReason);
            if (!guard) return;
            if (event->button() == Qt::LeftButton) {
                for (auto *item : scene()->items()) {
                    if (auto *node = dynamic_cast<NodeItem *>(item);
                        node && node->id == id && node->hyperlink == url) {
                        pressedLinkNodeId = id;
                        pressedLinkUrl = url;
                        linkPressPosition = position;
                        break;
                    }
                }
            }
            updatePanCursor(position);
            return;
        }
    }
    bool startPan = event->button() == Qt::MiddleButton;
    if (event->button() == Qt::LeftButton || event->button() == Qt::RightButton) {
        QPointer<MindMapView> guard(this);
        const bool empty = pick(event, false);
        if (!guard) return;
        startPan = empty && event->button() == Qt::LeftButton;
        event->accept();
    } else if (!startPan) {
        QGraphicsView::mousePressEvent(event);
    }
    if (startPan) {
        cancelNodeWidgetCamera();
        panning = event->button();
        panPosition = mapToScene(event->pos());
        event->accept();
    }
    updatePanCursor(event->pos());
}
void MindMapView::mouseMoveEvent(QMouseEvent *event) {
    if (!pressedNodeId.isEmpty() && (event->buttons() != Qt::LeftButton ||
        event->modifiers() != Qt::NoModifier || !viewport()->rect().contains(event->pos()) ||
        (event->pos() - nodePressPosition).manhattanLength() >= QApplication::startDragDistance())) {
        suppressNodeDoubleClick = true;
        clearNodeClickPress();
    }
    if (!reconnectedLinkId.isEmpty()) {
        if (!event->buttons().testFlag(Qt::LeftButton)) clearLinkReconnect();
        else updateLinkReconnect(event->pos());
        event->accept();
        return;
    }
    if (!linkSourceId.isEmpty()) {
        if (!event->buttons().testFlag(Qt::LeftButton)) clearLinkCreation();
        else updateLinkCreation(event->pos());
        event->accept();
        return;
    }
    if (!resizedNodeId.isEmpty()) {
        if (!event->buttons().testFlag(Qt::LeftButton) || !updateImageResize(event->pos())) clearImageResize();
        event->accept();
        return;
    }
    if (noteEditPressActive) {
        const QPoint position = event->pos();
        const auto *handle = dynamic_cast<NoteEditHandle *>(itemAt(position));
        const auto *node = handle ? static_cast<NodeItem *>(handle->parentItem()) : nullptr;
        if (!event->buttons().testFlag(Qt::LeftButton)) clearNoteEditPress();
        else if (!pressedNoteNodeId.isEmpty() && (!viewport()->rect().contains(position) ||
                 (position - notePressPosition).manhattanLength() >= QApplication::startDragDistance() ||
                 !node || node->id != pressedNoteNodeId || !node->isSelected() || !node->isVisible()))
            pressedNoteNodeId.clear();
        updatePanCursor(position);
        event->accept();
        return;
    }
    if (!pressedLinkNodeId.isEmpty()) {
        const QPoint position = event->pos();
        if (!event->buttons().testFlag(Qt::LeftButton) ||
            (position - linkPressPosition).manhattanLength() >= QApplication::startDragDistance())
            clearNodeLinkPress();
        updatePanCursor(position);
        event->accept();
        return;
    }
    if (panning != Qt::NoButton) {
        if (event->buttons().testFlag(panning)) {
            const QPoint current = event->pos();
            // Keep the original scene point under the pointer; incremental centering loses pixels.
            const QPointF delta = panPosition - mapToScene(current);
            pendingFit = false;
            pendingCenter.reset();
            preserveCenter(sceneCenter(*this, viewport()->size()) + delta);
            event->accept();
            return;
        }
        panning = Qt::NoButton;
    }
    if (!draggedNodeId.isEmpty()) {
        const QPoint position = event->pos();
        if (!event->buttons().testFlag(Qt::LeftButton)) clearNodeDrag();
        else {
            if (!nodeDragging && (position - dragPressPosition).manhattanLength() >= QApplication::startDragDistance())
                nodeDragging = true;
            if (nodeDragging) setDropTarget(dropTargetAt(position));
        }
        updatePanCursor(position);
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
    updatePanCursor(event->pos());
}
void MindMapView::mouseReleaseEvent(QMouseEvent *event) {
    const QString clickedNode = takeNodeClick(event);
    if (!reconnectedLinkId.isEmpty()) {
        event->accept();
        if (event->button() != Qt::LeftButton) {
            if (!event->buttons().testFlag(Qt::LeftButton)) clearLinkReconnect();
            return;
        }
        updateLinkReconnect(event->pos());
        const QString id = reconnectedLinkId, original = originalEndpointId;
        const bool source = reconnectSource;
        const QString target = reconnectDragging ? linkTargetAt(event->pos(), original) : QString();
        clearLinkReconnect();
        // No preview state or scene pointers survive the synchronous mutation.
        if (!target.isEmpty()) emit linkEndpointChangeRequested(id, source, original, target);
        return;
    }
    if (!linkSourceId.isEmpty()) {
        event->accept();
        if (event->button() != Qt::LeftButton) {
            if (!event->buttons().testFlag(Qt::LeftButton)) clearLinkCreation();
            return;
        }
        updateLinkCreation(event->pos());
        const QString source = linkSourceId;
        QString target;
        if (!readOnly && !basicMode && linkCreating) {
            if (auto *node = static_cast<NodeItem *>(nodeControlOwner(linkCreationHandle));
                node && node->id == source && node->isSelected() && node->isVisible())
                target = linkTargetAt(event->pos(), linkSourceId);
        }
        clearLinkCreation();
        // No preview state or scene pointers survive the synchronous mutation.
        if (!target.isEmpty()) emit linkCreationRequested(source, target);
        return;
    }
    if (!resizedNodeId.isEmpty()) {
        event->accept();
        if (event->button() != Qt::LeftButton) return;
        const bool validPosition = updateImageResize(event->pos());
        const QString id = resizedNodeId, url = resizedImageUrl;
        const QSizeF original = originalImageSize, size = resizedImageSize;
        bool commit = false;
        if (!readOnly && !basicMode && validPosition && imageResizeDragging && size != initialImageRectangle.size()) {
            auto *node = static_cast<NodeItem *>(resizedImageItem->parentItem());
            commit = node->isSelected() && node->id == id && node->image && node->image->url == url &&
                QSizeF(node->image->width, node->image->height) == original;
        }
        clearImageResize();
        // Receivers may rebuild or destroy this view. Keep only copied arguments.
        if (commit) emit imageResizeRequested(id, url, original, size);
        return;
    }
    if (noteEditPressActive) {
        const QPoint position = event->pos();
        event->accept();
        if (event->button() != Qt::LeftButton) return;
        const QString id = pressedNoteNodeId;
        bool activate = false;
        if (isEnabled() && !readOnly && !basicMode && selectedNodes.size() == 1 && selectedNodes.contains(id) &&
            viewport()->rect().contains(position) &&
            (position - notePressPosition).manhattanLength() < QApplication::startDragDistance()) {
            if (auto *handle = dynamic_cast<NoteEditHandle *>(itemAt(position));
                handle && handle->isVisible()) {
                auto *node = static_cast<NodeItem *>(handle->parentItem());
                activate = node && node->id == id && node->isSelected() && node->isVisible();
            }
        }
        clearNoteEditPress();
        updatePanCursor(position);
        // Receivers may replace the scene or delete the editor; nothing follows the signal.
        if (activate) emit noteEditRequested(id);
        return;
    }
    if (!pressedLinkNodeId.isEmpty()) {
        const QPoint position = event->pos();
        event->accept();
        if (event->button() != Qt::LeftButton) return;
        const QString id = pressedLinkNodeId, url = pressedLinkUrl;
        bool activate = false;
        if (viewport()->rect().contains(position) &&
            (position - linkPressPosition).manhattanLength() < QApplication::startDragDistance()) {
            if (auto *indicator = dynamic_cast<NodeLinkItem *>(itemAt(position))) {
                auto *node = static_cast<NodeItem *>(indicator->parentItem());
                activate = node->id == id && node->hyperlink == url;
            }
        }
        clearNodeLinkPress();
        updatePanCursor(position);
        // Receivers may replace the scene or delete the editor; nothing follows the signal.
        if (activate) emit nodeLinkActivated(id, url);
        return;
    }
    if (panning == Qt::NoButton && draggedNodeId.isEmpty() &&
        (dynamic_cast<NodeLinkItem *>(itemAt(event->pos())) || dynamic_cast<NoteEditHandle *>(itemAt(event->pos())))) {
        event->accept();
        updatePanCursor(event->pos());
        return;
    }
    if (!clickedNode.isEmpty()) {
        // A writable non-root press owns a pending drag even without any movement.
        clearNodeDrag();
        event->accept();
        updatePanCursor(event->pos());
        // Clear state before callbacks, but retain cancellation across Qt's second press.
        const QPointer<MindMapView> guard(this);
        const quint64 generation = gestureGeneration;
        emit nodeClicked(clickedNode, !suppressNodeDoubleClick);
        if (guard && (generation != gestureGeneration || selectedNodes.size() != 1 ||
                      !selectedNodes.contains(clickedNode))) suppressNodeDoubleClick = true;
        return;
    }
    if (panning != Qt::NoButton && event->button() == panning) {
        panning = Qt::NoButton; event->accept();
    } else if (!draggedNodeId.isEmpty()) {
        if (event->button() == Qt::LeftButton) {
            const QString source = draggedNodeId;
            const QString destination = nodeDragging ? dropTargetAt(event->pos()) : QString();
            // The move synchronously replaces the scene; clear before emitting.
            clearNodeDrag();
            event->accept();
            updatePanCursor(event->pos());
            if (!destination.isEmpty()) emit nodeMoveRequested(source, destination, -1);
            return;
        }
        event->accept();
    } else QGraphicsView::mouseReleaseEvent(event);
    updatePanCursor(event->pos());
}
void MindMapView::mouseDoubleClickEvent(QMouseEvent *event) {
    const QPointer<MindMapView> pointerGuard(this);
    const bool previousPointerSelection = pointerSelection;
    pointerSelection = true;
    const auto restorePointerSelection = qScopeGuard([pointerGuard, previousPointerSelection] {
        if (pointerGuard) pointerGuard->pointerSelection = previousPointerSelection;
    });
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier &&
        panning == Qt::NoButton && selectedNodes.size() <= 1 && !suppressNodeDoubleClick &&
        reconnectedLinkId.isEmpty() && linkSourceId.isEmpty() && resizedNodeId.isEmpty() &&
        pressedLinkNodeId.isEmpty() && !noteEditPressActive && draggedNodeId.isEmpty()) {
        // Hit the image itself, never walk up from its resize handle.
        if (auto *item = dynamic_cast<NodeImageItem *>(itemAt(event->pos()))) {
            if (!item->pixels.isNull()) {
                const QString id = static_cast<NodeItem *>(item->parentItem())->id;
                const QImage image = item->pixels;
                event->accept();
                // Receivers may replace the scene or destroy the editor synchronously.
                emit nodeImageActivated(id, image);
                return;
            }
        }
    }
    if (noteEditPressActive || dynamic_cast<NoteEditHandle *>(itemAt(event->pos()))) {
        clearNoteEditPress();
        event->accept();
        updatePanCursor(event->pos());
        return;
    }
    bool expansion = false;
    if (event->button() == Qt::LeftButton) {
        if (auto *node = dynamic_cast<NodeItem *>(targetAt(event->pos())))
            expansion = node->hasChildren && node->affordance().contains(node->mapFromScene(mapToScene(event->pos())));
    }
    if (panning != Qt::NoButton || nodeDragging || selectedNodes.size() > 1 || suppressNodeDoubleClick ||
        (!expansion && event->modifiers() != Qt::NoModifier)) {
        clearLinkReconnect();
        clearLinkCreation();
        clearImageResize();
        clearNodeLinkPress();
        clearNoteEditPress();
        clearNodeDrag();
        suppressNodeDoubleClick = false;
        event->accept();
        return;
    }
    if (!reconnectedLinkId.isEmpty() || dynamic_cast<LinkEndpointHandle *>(itemAt(event->pos()))) {
        clearLinkReconnect();
        event->accept();
        return;
    }
    if (!linkSourceId.isEmpty() || dynamic_cast<LinkCreationHandle *>(itemAt(event->pos()))) {
        clearLinkCreation();
        event->accept();
        return;
    }
    if (!resizedNodeId.isEmpty() || dynamic_cast<ImageResizeHandle *>(itemAt(event->pos()))) {
        clearImageResize();
        event->accept();
        return;
    }
    const bool nodeLink = !pressedLinkNodeId.isEmpty() ||
        dynamic_cast<NodeLinkItem *>(itemAt(event->pos()));
    clearNodeLinkPress();
    clearNoteEditPress();
    clearNodeDrag();
    if (nodeLink) {
        event->accept();
        updatePanCursor(event->pos());
        return;
    }
    if (event->button() == Qt::LeftButton) { event->accept(); pick(event, !expansion); }
    else QGraphicsView::mouseDoubleClickEvent(event);
}
void MindMapView::wheelEvent(QWheelEvent *event) {
    cancelNodeWidgetCamera();
    clearLinkReconnect();
    clearLinkCreation();
    clearImageResize();
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        const QPoint position = event->position().toPoint();
        const QPointF before = mapToScene(position);
        zoom(std::pow(1.2, event->angleDelta().y() / 120.0));
        const QPointF after = mapToScene(position);
        preserveCenter(sceneCenter(*this, viewport()->size()) + before - after);
        updateTopicEditorGeometry();
        event->accept();
    } else if (event->modifiers().testFlag(Qt::ShiftModifier) &&
               event->angleDelta().x() == 0 && event->pixelDelta().x() == 0) {
        if (event->pixelDelta().y() != 0) {
            auto *bar = horizontalScrollBar();
            const int before = bar->value();
            qint64 delta = event->pixelDelta().y();
            if (bar->invertedControls()) delta = -delta;
            bar->setValue(static_cast<int>(std::clamp(qint64(before) + delta,
                                                     qint64(bar->minimum()), qint64(bar->maximum()))));
            event->setAccepted(bar->value() != before);
        } else {
            // Strip Shift so Qt keeps normal line stepping and fine-angle accumulation.
            QWheelEvent horizontal(event->position(), event->globalPosition(), QPoint(),
                                   QPoint(event->angleDelta().y(), 0), event->buttons(),
                                   event->modifiers() & ~Qt::ShiftModifier, event->phase(),
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                                   event->inverted(), event->source(), event->pointingDevice());
#else
                                   event->inverted(), event->source());
#endif
            QGraphicsView::wheelEvent(&horizontal);
            event->setAccepted(horizontal.isAccepted());
        }
    } else QGraphicsView::wheelEvent(event);
}
void MindMapView::preserveCenter(const QPointF &center) {
    // QGraphicsView otherwise recenters a small scene and clamps near its edges.
    const QSizeF visible = mapToScene(viewport()->rect()).boundingRect().size();
    const QRectF frame(center - QPointF(visible.width() / 2, visible.height() / 2), visible);
    setSceneRect(scene()->sceneRect().united(frame.adjusted(-4, -4, 4, 4)));
    centerOn(center);
    // Qt5 truncates centerOn scrollbar coordinates; correct integral pixel drift.
    const QPointF midpoint(viewport()->width() / 2.0, viewport()->height() / 2.0);
    const QPointF offset = viewportTransform().map(center) - midpoint;
    const int horizontalOffset = qRound(offset.x()) * (isRightToLeft() ? -1 : 1);
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + horizontalOffset);
    verticalScrollBar()->setValue(verticalScrollBar()->value() + qRound(offset.y()));
}
void MindMapView::schedulePendingCamera() {
    if ((!pendingFit && !pendingCenter) || cameraScheduled || !isVisible()) return;
    cameraScheduled = true;
    QTimer::singleShot(0, this, [this] {
        cameraScheduled = false;
        if (!isVisible() || viewport()->width() <= 0 || viewport()->height() <= 0) return;
        if (pendingCenter) {
            const QPointF center = *pendingCenter;
            pendingCenter.reset();
            preserveCenter(center);
            updateTopicEditorGeometry();
        } else if (pendingFit) fit(currentZoomMode);
    });
}
void MindMapView::resizeEvent(QResizeEvent *event) {
    clearLinkReconnect();
    clearLinkCreation();
    clearImageResize();
    const QPointF center = sceneCenter(*this, event->oldSize());
    QGraphicsView::resizeEvent(event);
    if (pendingFit || pendingCenter) schedulePendingCamera();
    else if (event->oldSize().isValid()) preserveCenter(center);
    updateTopicEditorGeometry();
}
void MindMapView::showEvent(QShowEvent *event) {
    QGraphicsView::showEvent(event);
    schedulePendingCamera();
}
void MindMapView::changeEvent(QEvent *event) {
    QGraphicsView::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && !isActiveWindow()) {
        clearLinkReconnect();
        clearLinkCreation();
        clearImageResize();
        clearNodeLinkPress();
        clearNoteEditPress();
        clearNodeDrag();
    }
    if (event->type() == QEvent::FontChange || event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange) {
        setBackgroundBrush(palette().brush(QPalette::Base));
        emit appearanceChanged();
    }
}
}
