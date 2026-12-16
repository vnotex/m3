#include "m3/qt/editor.h"
#include "mindmap_controller.h"
#include "mindmap_view.h"
#include <m3/qt/emoji_line_edit.h>
#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QDialog>
#include <QDir>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFile>
#include <QFrame>
#include <QFormLayout>
#include <QGridLayout>
#include <QIconEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPen>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QResource>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScreen>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringList>
#include <QStringListModel>
#include <functional>
#include <QTextBrowser>
#include <QToolButton>
#include <QToolBar>
#include <QTimer>
#include <QLabel>
#include <QVBoxLayout>
#include <QUrl>
#include <QWindow>
#include <QWidgetAction>
#include <algorithm>
#include <iterator>
#include <optional>

static void initializeM3Resources() {
    Q_INIT_RESOURCE(m3_resources);
}

namespace m3::qt {
namespace {
const QString nodeClipboardMimeType = QStringLiteral("application/x-m3-nodes+json");
QString droppedLocalFilePath(const QMimeData *mime) {
    if (!mime) return {};
    const auto urls = mime->urls();
    if (urls.size() != 1 || !urls.front().isValid() || !urls.front().isLocalFile()) return {};
    const QString path = urls.front().toLocalFile();
    if (path.isEmpty() || path.contains(QChar::Null) || !QDir::isAbsolutePath(path)) return {};
    return path;
}
QString loadStyleSheet(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Cannot load embedded stylesheet %s: %s", qPrintable(path), qPrintable(file.errorString()));
    return QString::fromUtf8(file.readAll());
}
// Lucide: https://lucide.dev/icons/rotate-ccw; notice: third_party/lucide/LICENSE.
class RotateCcwIconEngine final : public QIconEngine {
public:
    explicit RotateCcwIconEngine(const QPalette &palette) : palette(palette) {}
    QIconEngine *clone() const override { return new RotateCcwIconEngine(*this); }
    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override {
        if (rect.isEmpty()) return;
        static const QPainterPath glyph = [] {
            QPainterPath path;
            path.moveTo(3, 12);
            path.arcTo(QRectF(3, 3, 18, 18), 180, 270);
            path.arcTo(QRectF(2.2866781853, 2.9999310106, 19.5, 19.5),
                       90.2155395051, 43.8151773805);
            path.lineTo(3, 8);
            path.moveTo(3, 3);
            path.lineTo(3, 8);
            path.lineTo(8, 8);
            return path;
        }();
        const auto group = mode == QIcon::Disabled ? QPalette::Disabled : palette.currentColorGroup();
        const auto role = mode == QIcon::Selected ? QPalette::HighlightedText : QPalette::ButtonText;
        const qreal side = qMin(rect.width(), rect.height());
        painter->save();
        painter->translate(rect.x() + (rect.width() - side) / 2, rect.y() + (rect.height() - side) / 2);
        painter->scale(side / 24, side / 24);
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setBrush(Qt::NoBrush);
        painter->setPen(QPen(palette.color(group, role), 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPath(glyph);
        painter->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        if (size.isEmpty()) return QPixmap();
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, QRect(QPoint(0, 0), size), mode, state);
        painter.end();
        return result;
    }
private:
    QPalette palette;
};
class ShortcutHelpPopup final : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(m3::qt::ShortcutHelpPopup)
public:
    ShortcutHelpPopup(MindMapEditor *host, MindMapView *canvas, const QString &help)
        : QDialog(host, Qt::Popup), view(canvas) {
        setObjectName(QStringLiteral("shortcutHelpPopup"));
        setWindowTitle(tr("Keyboard shortcuts"));
        auto *layout = new QVBoxLayout(this);
        browser = new QTextBrowser(this);
        browser->setObjectName(QStringLiteral("shortcutHelpBrowser"));
        browser->setAccessibleName(tr("Keyboard shortcuts"));
        browser->setLineWrapMode(QTextEdit::NoWrap);
        browser->setHtml(help);
        layout->addWidget(browser, 1);
        layout->addWidget(new QLabel(tr("Press %1 or click outside to close").arg(QKeySequence(Qt::Key_Escape).toString(QKeySequence::NativeText)), this));
        setFocusProxy(browser);
    }
    void setHelpText(const QString &help) { browser->setHtml(help); }
protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (event->matches(QKeySequence::Cancel)) {
            const QPointer<MindMapView> canvas = view;
            event->accept();
            reject();
            if (canvas && canvas->window()->isActiveWindow()) canvas->setFocus(Qt::OtherFocusReason);
            return;
        }
        QDialog::keyPressEvent(event);
    }
    void mousePressEvent(QMouseEvent *event) override {
        if (!rect().contains(event->pos())) setAttribute(Qt::WA_NoMouseReplay);
        QDialog::mousePressEvent(event);
    }
private:
    QPointer<MindMapView> view;
    QTextBrowser *browser;
};
constexpr int fontSizePresetCount = 13;
void populateFontSizes(QComboBox *combo) {
    combo->setEditable(false);
    combo->setAccessibleName(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Font size"));
    combo->addItem(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Default"), 0.0);
    for (const int size : {10, 12, 14, 16, 18, 20, 24, 28, 32, 40, 48, 64})
        combo->addItem(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "%1 px").arg(size), double(size));
}
void syncFontSize(QComboBox *combo, qreal size) {
    const QSignalBlocker blocker(combo);
    int index = combo->findData(double(size));
    if (index < 0) {
        if (combo->count() > fontSizePresetCount) combo->removeItem(fontSizePresetCount);
        combo->addItem(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "%1 px").arg(QString::number(size, 'g', 6)), double(size));
        index = fontSizePresetCount;
    } else if (index < fontSizePresetCount && combo->count() > fontSizePresetCount) {
        combo->removeItem(fontSizePresetCount);
    }
    combo->setCurrentIndex(index);
}
class FontSizeAction final : public QWidgetAction {
public:
    FontSizeAction(QObject *parent, std::function<void(qreal)> apply)
        : QWidgetAction(parent), apply(std::move(apply)) {
        setObjectName(QStringLiteral("fontSize"));
        setText(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Font size"));
        setToolTip(text());
        connect(this, &QAction::changed, this, [this] {
            if (!isEnabled()) hidePopups();
        });
    }
    void synchronize(qreal size) {
        currentSize = size;
        for (auto *widget : createdWidgets()) syncFontSize(static_cast<QComboBox *>(widget), size);
    }
    void hidePopups() {
        for (auto *widget : createdWidgets()) static_cast<QComboBox *>(widget)->hidePopup();
    }
protected:
    QWidget *createWidget(QWidget *parent) override {
        auto *combo = new QComboBox(parent);
        combo->setObjectName(QStringLiteral("toolbarFontSize"));
        populateFontSizes(combo);
        syncFontSize(combo, currentSize);
        combo->setToolTip(text());
        combo->setEnabled(isEnabled());
        combo->installEventFilter(this);
        connect(combo, QOverload<int>::of(&QComboBox::activated), this, [this, combo](int index) {
            if (isEnabled()) apply(combo->itemData(index).toDouble());
        });
        return combo;
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event->type() == QEvent::Hide || event->type() == QEvent::EnabledChange) {
            if (auto *combo = qobject_cast<QComboBox *>(watched)) combo->hidePopup();
        }
        return QWidgetAction::eventFilter(watched, event);
    }
private:
    std::function<void(qreal)> apply;
    qreal currentSize = 0;
};
class NodeColorPalette final : public QWidget {
public:
    NodeColorPalette(QWidget *parent, const QString &namePrefix, std::function<void(const QJsonValue &)> apply)
        : QWidget(parent), apply(std::move(apply)) {
        auto *layout = new QGridLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(6);
        static const QString sheet = loadStyleSheet(QStringLiteral(":/m3/qt/color_swatch.qss"));
        auto makeSwatch = [&](const QString &background, const QString &contrast) {
            auto *button = new QToolButton(this);
            button->setCheckable(true);
            button->setFocusPolicy(Qt::StrongFocus);
            button->setMinimumWidth(24);
            button->setFixedHeight(26);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            button->setToolButtonStyle(Qt::ToolButtonTextOnly);
            button->setStyleSheet(sheet.arg(background, contrast));
            const int index = swatches.size();
            layout->addWidget(button, index / 6, index % 6);
            swatches.append(button);
            connect(button, &QToolButton::clicked, this, [this, index] { activateIndex(index); });
            return button;
        };
        auto *automatic = makeSwatch(QStringLiteral("palette(button)"), QStringLiteral("palette(button-text)"));
        automatic->setObjectName(namePrefix + QStringLiteral("nodeDefaultColor"));
        automatic->setText(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Auto"));
        automatic->setAccessibleName(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Default color"));
        for (const auto &entry : nodeColors) {
            const QString hex = QString::fromLatin1(entry.hex);
            const QString label = QCoreApplication::translate("m3::qt::NodePropertiesPanel", "%1 (%2)").arg(QCoreApplication::translate("m3::qt::NodeColors", entry.name), hex);
            const QString contrast = QColor(hex).lightnessF() > 0.55 ? QStringLiteral("#202020") : QStringLiteral("#ffffff");
            const int index = swatches.size();
            auto *button = makeSwatch(hex, contrast);
            button->setObjectName(namePrefix + QStringLiteral("nodeColor_") + hex.mid(1));
            // Preserve the card's editor-wide palette enumeration contract.
            if (namePrefix.isEmpty()) button->setProperty("color", hex);
            button->setAccessibleName(label);
            button->setToolTip(label);
            button->setText(QString::number((index / 6 + 1) * 10 + index % 6 + 1));
        }
    }
    void setColor(const QColor &color, const QString &autoToolTip) {
        currentColor = color;
        swatches.front()->setToolTip(autoToolTip);
        syncChecks();
    }
    void activateIndex(int index) {
        if (!isEnabled() || index < 0 || index >= swatches.size()) return;
        const QJsonValue value = index == 0 ? QJsonValue(QJsonValue::Null)
            : QJsonValue(QString::fromLatin1(nodeColors[index - 1].hex));
        apply(value);
    }
private:
    QList<QToolButton *> swatches;
    QColor currentColor;
    std::function<void(const QJsonValue &)> apply;
    void syncChecks() {
        for (int index = 0; index < swatches.size(); ++index) {
            const QSignalBlocker blocker(swatches[index]);
            swatches[index]->setChecked(index == 0 ? !currentColor.isValid()
                : currentColor == QColor(QString::fromLatin1(nodeColors[index - 1].hex)));
        }
    }
};
class ColorMenu final : public QMenu {
public:
    explicit ColorMenu(QWidget *parent) : QMenu(parent) {
        connect(this, &QMenu::aboutToHide, this, [this] { pendingRow = 0; });
        connect(qApp, &QApplication::focusChanged, this, [this] { pendingRow = 0; });
    }
    NodeColorPalette *palette = nullptr;
protected:
    bool event(QEvent *event) override {
        if (event->type() == QEvent::ShortcutOverride) {
            const auto *key = static_cast<QKeyEvent *>(event);
            if ((key->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier &&
                key->key() >= Qt::Key_0 && key->key() <= Qt::Key_9) {
                event->accept();
                return true;
            }
        }
        return QMenu::event(event);
    }
    void keyPressEvent(QKeyEvent *event) override {
        const int digit = event->key() - Qt::Key_0;
        if ((event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier && digit >= 0 && digit <= 9) {
            event->accept();
            if (!palette || !palette->isEnabled() || event->isAutoRepeat()) return;
            if (!pendingRow) {
                if (digit >= 1 && digit <= 4) pendingRow = digit;
            } else {
                const int row = pendingRow;
                pendingRow = 0;
                if (digit >= 1 && digit <= 6) palette->activateIndex((row - 1) * 6 + digit - 1);
            }
            return;
        }
        pendingRow = 0;
        QMenu::keyPressEvent(event);
    }
private:
    int pendingRow = 0;
};
class InputMenu final : public QMenu {
public:
    explicit InputMenu(QWidget *parent) : QMenu(parent) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS) || defined(Q_OS_MAC)
        // Keep an independent input focus window: the toolbar extension can
        // reclaim Windows popup keyboard routing while this submenu remains visible.
        setWindowFlags(Qt::Tool | Qt::NoDropShadowWindowHint);
        setAttribute(Qt::WA_ShowWithoutActivating, false);
        connect(this, &QMenu::aboutToShow, this, [this] {
            previousModality = windowModality();
#if defined(Q_OS_MACOS) || defined(Q_OS_MAC)
            setWindowModality(Qt::ApplicationModal);
#else
            // Windows suppresses native presses on disabled modal owners before Qt
            // can see them. Keep the owner enabled and consume outside presses below.
            setWindowModality(Qt::NonModal);
#endif
            qApp->installEventFilter(this);
        });
        connect(this, &QMenu::aboutToHide, this, [this] {
            qApp->removeEventFilter(this);
            setWindowModality(previousModality);
        });
#endif
    }
    QPointer<QLineEdit> input;
protected:
    void showEvent(QShowEvent *event) override {
        QMenu::showEvent(event);
        if ((windowFlags() & Qt::WindowType_Mask) == Qt::Tool) {
            QTimer::singleShot(0, this, [this] {
                if (!isVisible() || !input || !input->isEnabled()) return;
                const QPointer<InputMenu> guard(this);
                const QRect available = screen()->availableGeometry();
                move(qBound(available.left(), x(), qMax(available.left(), available.right() - width() + 1)),
                     qBound(available.top(), y(), qMax(available.top(), available.bottom() - height() + 1)));
                if (!guard) return;
                raise();
                if (!guard) return;
                activateWindow();
                if (guard && input) input->setFocus(Qt::PopupFocusReason);
            });
        } else if (input && input->isEnabled()) input->setFocus(Qt::PopupFocusReason);
    }
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            // The input gets first refusal; otherwise Enter must not close a menu.
            event->accept();
            return;
        }
        QMenu::keyPressEvent(event);
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (isVisible() && (windowFlags() & Qt::WindowType_Mask) == Qt::Tool) {
            if (event->type() == QEvent::ApplicationDeactivate) hide();
            else if (event->type() == QEvent::MouseButtonPress) {
                // Inspect native windows before modal filtering suppresses outside
                // QWidget delivery. The category dropdown remains an owned child.
                auto *widget = qobject_cast<QWidget *>(watched);
                if (auto *window = qobject_cast<QWindow *>(watched)) widget = QWidget::find(window->winId());
                // QWidget::isAncestorOf stops at window boundaries; a combo popup
                // is a window, but its parentWidget chain still belongs to this menu.
                auto *owner = widget;
                while (owner && owner != this) owner = owner->parentWidget();
                if (widget && !owner) {
                    hide();
                    return true;
                }
            }
        }
        return false;
    }
private:
    Qt::WindowModality previousModality = Qt::NonModal;
};
QStringList commaValues(const QString &text) {
    QStringList values;
    for (const auto &part : text.split(QLatin1Char(','))) {
        const QString value = part.trimmed();
        if (!value.isEmpty()) values.append(value);
    }
    return values;
}
class TagLineEdit final : public QLineEdit {
public:
    TagLineEdit(QWidget *parent, MindMapController *model, std::function<void(const QJsonObject &)> apply)
        : QLineEdit(parent), controller(model) {
        // QLineEdit::setCompleter would replace the whole comma-separated field.
        suggestions.setWidget(this);
        auto *list = suggestions.popup();
        // InputMenu treats clicks on an unowned popup as outside presses.
        list->setParent(this, list->windowFlags());
        connect(&suggestions, QOverload<const QString &>::of(&QCompleter::activated), this, &TagLineEdit::choose);
        connect(this, &QLineEdit::textEdited, this, [this] { if (!inserting) suggest(); });
        connect(this, &QLineEdit::cursorPositionChanged, this, [this](int, int position) {
            if (suggestions.popup()->isVisible() && position != suggestedAt) suggest();
        });
        connect(this, &QLineEdit::textChanged, this, [this, apply](const QString &text) {
            // Only this one synchronous change leaves all other nodes' tags intact.
            const QScopedValueRollback<quint64> guard(ownRevision, controller->revision() + 1);
            apply({{QStringLiteral("tags"), QJsonArray::fromStringList(commaValues(text))}});
        });
        connect(model, &MindMapController::selectionChanged, this, &TagLineEdit::invalidate);
        connect(model, &MindMapController::documentChanged, this, [this] {
            if (controller->revision() != ownRevision || controller->documentGeneration() != generation) invalidate();
        });
    }
protected:
    void showEvent(QShowEvent *event) override {
        openingMenu = qobject_cast<QMenu *>(window()) != nullptr;
        QLineEdit::showEvent(event);
    }
    void focusInEvent(QFocusEvent *event) override {
        QLineEdit::focusInEvent(event);
        // InputMenu may still be adjusting its position and activating its window.
        if (openingMenu) {
            openingMenu = false;
            QTimer::singleShot(0, this, &TagLineEdit::suggest);
        }
    }
private:
    void suggest() {
        if (!hasFocus() || !isVisible() || !isEnabled() || isReadOnly()) return;
        if (!candidates) {
            generation = controller->documentGeneration();
            candidates = controller->tagCandidates();
        }
        const auto range = tokenRange();
        const QString query = text().mid(range.first, range.second - range.first);
        const auto used = commaValues(text());
        QStringList matches;
        for (const auto &tag : *candidates)
            if (tag.contains(query, Qt::CaseInsensitive) && !used.contains(tag)) matches.append(tag);
        suggestedAt = cursorPosition();
        entries.setStringList(matches);
        suggestions.complete();
    }
protected:
    void mouseReleaseEvent(QMouseEvent *event) override {
        QLineEdit::mouseReleaseEvent(event);
        if (event->button() == Qt::LeftButton && !hasSelectedText()) suggest();
    }
    bool event(QEvent *event) override {
        if (event->type() == QEvent::EnabledChange || event->type() == QEvent::ReadOnlyChange)
            suggestions.popup()->hide();
        if (event->type() == QEvent::ShortcutOverride && suggestions.popup()->isVisible()) {
            const int key = static_cast<QKeyEvent *>(event)->key();
            if (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter ||
                key == Qt::Key_Up || key == Qt::Key_Down) {
                event->accept();
                return true;
            }
        }
        return QLineEdit::event(event);
    }
    void keyPressEvent(QKeyEvent *event) override {
        auto *list = suggestions.popup();
        const int key = event->key();
        if (key == Qt::Key_Down && !list->isVisible()) suggest();
        if (list->isVisible()) {
            if (key == Qt::Key_Up || key == Qt::Key_Down) {
                QCoreApplication::sendEvent(list, event);
                return;
            }
            if (key == Qt::Key_Escape) {
                list->hide();
                event->accept();
                return;
            }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                const auto index = list->currentIndex();
                list->hide();
                if (index.isValid()) {
                    event->accept();
                    choose(index.data().toString());
                    return;
                }
            }
        }
        QLineEdit::keyPressEvent(event);
    }
private:
    MindMapController *controller;
    QStringListModel entries;
    QCompleter suggestions{&entries};
    std::optional<QStringList> candidates;
    quint64 generation = 0, ownRevision = 0;
    int suggestedAt = 0;
    bool inserting = false, openingMenu = false;
    void invalidate() {
        candidates.reset();
        suggestions.popup()->hide();
    }
    QPair<int, int> tokenRange() const {
        const QString value = text();
        const int caret = cursorPosition();
        int start = caret ? int(value.lastIndexOf(QLatin1Char(','), caret - 1)) + 1 : 0;
        int end = int(value.indexOf(QLatin1Char(','), caret));
        if (end < 0) end = int(value.size());
        while (start < end && value[start].isSpace()) ++start;
        while (end > start && value[end - 1].isSpace()) --end;
        return {start, end};
    }
    void choose(const QString &tag) {
        if (!candidates || !isVisible() || !isEnabled() || isReadOnly()) return;
        const auto range = tokenRange();
        const bool last = text().indexOf(QLatin1Char(','), cursorPosition()) < 0;
        const QScopedValueRollback<bool> guard(inserting, true);
        suggestions.popup()->hide();
        setSelection(range.first, (last ? int(text().size()) : range.second) - range.first);
        insert(last ? tag + QStringLiteral(", ") : tag);
    }
};
} // namespace

QMenu *createColorMenu(QWidget *parent, const QString &autoToolTip,
                       std::function<QColor()> currentColor, std::function<void(const QColor &)> apply) {
    auto *menu = new ColorMenu(parent);
    QObject::connect(menu, &QMenu::aboutToShow, menu,
                     [menu, autoToolTip, currentColor = std::move(currentColor),
                      apply = std::move(apply)]() mutable {
        // Avoid constructing a grid of buttons for every unopened toolbar menu.
        if (!menu->palette) {
            initializeM3Resources();
            auto choose = [menu, apply = std::move(apply)](const QJsonValue &value) {
                if (!menu->isVisible() || !menu->isEnabled()) return;
                const QPointer<QMenu> guard(menu);
                apply(value.isNull() ? QColor() : QColor(value.toString()));
                if (guard) menu->hide();
            };
            menu->palette = new NodeColorPalette(menu, QString(), std::move(choose));
            auto *action = new QWidgetAction(menu);
            action->setDefaultWidget(menu->palette);
            menu->addAction(action);
        }
        menu->palette->setColor(currentColor(), autoToolTip);
    });
    return menu;
}

class MindMapEditor::NodePropertiesPanel final : public QFrame {
    Q_DECLARE_TR_FUNCTIONS(m3::qt::NodePropertiesPanel)
public:
    NodePropertiesPanel(MindMapEditor *host, MindMapView *canvas, MindMapController *model, bool separate)
        : QFrame(host), editor(host), view(canvas), controller(model), separated(separate) {
        setObjectName(QStringLiteral("nodePropertiesPanel"));
        setAccessibleName(tr("Node Properties"));
        static const QString panelStyleSheet = loadStyleSheet(QStringLiteral(":/m3/qt/node_properties.qss"));
        setStyleSheet(panelStyleSheet);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        heading = new QWidget(this);
        auto *header = new QVBoxLayout(heading);
        header->setContentsMargins(12, 8, 8, 9);
        header->setSpacing(2);
        auto *titleRow = new QHBoxLayout;
        title = new QLabel(tr("Topic"), heading);
        title->setObjectName(QStringLiteral("nodePropertiesTitle"));
        title->setTextFormat(Qt::PlainText);
        title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        toggle = new QToolButton(heading);
        toggle->setObjectName(QStringLiteral("nodePropertiesToggle"));
        toggle->setCheckable(true);
        toggle->setChecked(separated);
        toggle->setVisible(!separated);
        toggle->setFixedSize(28, 28);
        toggle->setAutoRaise(true);
        toggle->setFocusPolicy(Qt::StrongFocus);
        titleRow->addWidget(title, 1);
        titleRow->addWidget(toggle);
        header->addLayout(titleRow);
        subtitle = new QLabel(heading);
        subtitle->setTextFormat(Qt::PlainText);
        subtitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        subtitle->setFixedHeight(subtitle->fontMetrics().height());
        header->addWidget(subtitle);
        layout->addWidget(heading);
        scroll = new QScrollArea(this);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setMinimumSize(0, 0);
        body = new QWidget(scroll);
        auto *content = new QVBoxLayout(body);
        content->setContentsMargins(12, 8, 12, 12);
        content->setSpacing(8);
        auto section = [this, content](const QString &text) {
            auto *label = new QLabel(text, body);
            auto font = label->font();
            font.setBold(true);
            label->setFont(font);
            content->addWidget(label);
        };
        section(tr("Appearance"));
        auto *fontRow = new QHBoxLayout;
        auto *sizeLabel = new QLabel(tr("&Size"), body);
        fontSize = new QComboBox(body);
        fontSize->setObjectName(QStringLiteral("nodeFontSize"));
        populateFontSizes(fontSize);
        sizeLabel->setBuddy(fontSize);
        bold = new QToolButton(body);
        bold->setObjectName(QStringLiteral("nodeBold"));
        bold->setText(QStringLiteral("B"));
        bold->setToolButtonStyle(Qt::ToolButtonTextOnly);
        bold->setAccessibleName(tr("Bold"));
        bold->setCheckable(true);
        bold->setFocusPolicy(Qt::StrongFocus);
        auto boldFont = bold->font();
        boldFont.setBold(true);
        bold->setFont(boldFont);
        italic = new QToolButton(body);
        italic->setObjectName(QStringLiteral("nodeItalic"));
        italic->setText(QStringLiteral("I"));
        italic->setToolButtonStyle(Qt::ToolButtonTextOnly);
        italic->setAccessibleName(tr("Italic"));
        italic->setCheckable(true);
        italic->setFocusPolicy(Qt::StrongFocus);
        auto italicFont = italic->font();
        italicFont.setItalic(true);
        italic->setFont(italicFont);
        reset = new QToolButton(body);
        reset->setObjectName(QStringLiteral("nodeResetAppearance"));
        reset->setText(tr("Reset appearance"));
        reset->setAccessibleName(tr("Reset appearance"));
        reset->setToolTip(tr("Restore default font, text color and fill"));
        reset->setToolButtonStyle(Qt::ToolButtonIconOnly);
        reset->setFocusPolicy(Qt::StrongFocus);
        reset->setIconSize(QSize(16, 16));
        reset->setIcon(QIcon(new RotateCcwIconEngine(reset->palette())));
        reset->installEventFilter(this);
        fontRow->addWidget(sizeLabel);
        fontRow->addWidget(fontSize, 1);
        fontRow->addWidget(bold);
        fontRow->addWidget(italic);
        fontRow->addWidget(reset);
        content->addLayout(fontRow);
        auto *modeRow = new QHBoxLayout;
        auto *modes = new QButtonGroup(this);
        textColor = new QToolButton(body);
        fillColor = new QToolButton(body);
        textColor->setObjectName(QStringLiteral("nodeTextColor"));
        fillColor->setObjectName(QStringLiteral("nodeFillColor"));
        textColor->setText(tr("Text"));
        fillColor->setText(tr("Fill"));
        textColor->setAccessibleName(tr("Text color"));
        fillColor->setAccessibleName(tr("Fill color"));
        for (auto *button : {textColor, fillColor}) {
            button->setCheckable(true);
            button->setFocusPolicy(Qt::StrongFocus);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            modes->addButton(button);
            modeRow->addWidget(button);
            connect(button, &QToolButton::toggled, this, [this](bool checked) { if (checked) refreshColors(); });
        }
        content->addLayout(modeRow);
        palette = new NodeColorPalette(body, QString(), [this](const QJsonValue &color) {
            applyStyle({{colorKey(), color}});
        });
        content->addWidget(palette);
        auto *separator = new QFrame(body);
        separator->setObjectName(QStringLiteral("nodePropertiesSeparator"));
        content->addWidget(separator);
        section(tr("Details"));
        fields = new QFormLayout;
        fields->setContentsMargins(0, 0, 0, 0);
        fields->setSpacing(8);
        fields->setRowWrapPolicy(QFormLayout::WrapLongRows);
        fields->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        auto line = [this](const char *name, const QString &label, const QString &accessible, QLineEdit *input = nullptr) {
            if (!input) input = new QLineEdit(body);
            input->setObjectName(QString::fromLatin1(name));
            input->setAccessibleName(accessible);
            input->setMinimumWidth(80);
            auto *caption = new QLabel(label, body);
            caption->setBuddy(input);
            fields->addRow(caption, input);
            return input;
        };
        tags = line("nodeTags", tr("&Tags") + QLatin1Char(' '), tr("Tags"),
                    new TagLineEdit(body, model, [this](const QJsonObject &patch) { apply(patch); }));
        icons = new EmojiLineEdit(body);
        line("nodeIcons", tr("&Icons"), tr("Icons"), icons);
        url = new QLineEdit(body);
        url->setObjectName(QStringLiteral("nodeUrl"));
        url->setAccessibleName(tr("URL"));
        url->setMinimumWidth(80);
        urlActionButton = new QToolButton(body);
        urlActionButton->setObjectName(QStringLiteral("nodeUrlAction"));
        urlActionButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
        urlActionButton->setFocusPolicy(Qt::StrongFocus);
        urlActionButton->setIconSize(QSize(16, 16));
        urlActionButton->setVisible(false);
        auto *urlRow = new QHBoxLayout;
        urlRow->setContentsMargins(0, 0, 0, 0);
        urlRow->setSpacing(4);
        urlRow->addWidget(url, 1);
        urlRow->addWidget(urlActionButton);
        auto *urlLabel = new QLabel(tr("&URL"), body);
        urlLabel->setBuddy(url);
        fields->addRow(urlLabel, urlRow);
        imageUrl = line("nodeImageUrl", tr("I&mage"), tr("Image"));
        imageUrl->setPlaceholderText(tr("Image URL or reference"));
        tags->setPlaceholderText(tr("Separate with commas"));
        icons->setPlaceholderText(tr("Search emoji names or paste emoji"));
        icons->setToolTip(tr(
            "<qt><p align=\"left\" style=\"margin-top: 0; margin-bottom: 6px;\">"
            "Search by emoji name, or paste emoji.<br>"
            "Separate multiple icons with commas.</p>"
            "<table cellspacing=\"0\" cellpadding=\"2\">"
            "<tr><td align=\"left\" valign=\"top\"><nobr><b>Ctrl+H / Ctrl+L</b></nobr></td>"
            "<td align=\"left\" valign=\"top\">Move left / right</td></tr>"
            "<tr><td align=\"left\" valign=\"top\"><nobr><b>Ctrl+J / Ctrl+K</b></nobr></td>"
            "<td align=\"left\" valign=\"top\">Move down / up</td></tr>"
            "<tr><td align=\"left\" valign=\"top\"><nobr><b>Up / Down</b></nobr></td>"
            "<td align=\"left\" valign=\"top\">Previous / next emoji</td></tr>"
            "<tr><td align=\"left\" valign=\"top\"><nobr><b>Ctrl+PgUp / Ctrl+PgDn</b></nobr></td>"
            "<td align=\"left\" valign=\"top\">Previous / next category</td></tr>"
            "<tr><td align=\"left\" valign=\"top\"><nobr><b>Enter</b></nobr></td>"
            "<td align=\"left\" valign=\"top\">Use selected emoji</td></tr>"
            "<tr><td align=\"left\" valign=\"top\"><nobr><b>Esc</b></nobr></td>"
            "<td align=\"left\" valign=\"top\">Close picker</td></tr>"
            "</table></qt>"));
        url->setPlaceholderText(tr("URL or reference"));
        content->addLayout(fields);
        content->addStretch();
        scroll->setWidget(body);
        layout->addWidget(scroll, 1);
        textColor->setChecked(true);
        connect(toggle, &QToolButton::toggled, this, [this](bool expanded) {
            if (separated || relocating) return;
            const QPointer<NodePropertiesPanel> guard(this);
            embeddedExpanded = expanded;
            pendingColorRow = 0;
            reposition();
            if (guard) toggle->setFocus(Qt::OtherFocusReason);
        });
        collapseShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
        collapseShortcut->setContext(Qt::WidgetWithChildrenShortcut);
        collapseShortcut->setEnabled(!separated);
        connect(collapseShortcut, &QShortcut::activated, this, [this] { collapse(); });
        connect(fontSize, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] {
            const double size = fontSize->currentData().toDouble();
            applyStyle({{QStringLiteral("fontSize"), size > 0 ? QJsonValue(size) : QJsonValue(QJsonValue::Null)}});
        });
        connect(bold, &QToolButton::toggled, this, [this](bool checked) {
            applyStyle({{QStringLiteral("fontWeight"), checked ? QStringLiteral("bold") : QStringLiteral("normal")}});
        });
        connect(italic, &QToolButton::toggled, this, [this](bool checked) {
            applyStyle({{QStringLiteral("fontStyle"), checked ? QStringLiteral("italic") : QStringLiteral("normal")}});
        });
        connect(reset, &QToolButton::clicked, this, [this] {
            applyStyle({{QStringLiteral("fontSize"), QJsonValue(QJsonValue::Null)},
                        {QStringLiteral("fontWeight"), QJsonValue(QJsonValue::Null)},
                        {QStringLiteral("fontStyle"), QJsonValue(QJsonValue::Null)},
                        {QStringLiteral("color"), QJsonValue(QJsonValue::Null)},
                        {QStringLiteral("background"), QJsonValue(QJsonValue::Null)}});
        });
        connect(icons, &QLineEdit::textChanged, this, [this](const QString &text) {
            apply({{QStringLiteral("icons"), QJsonArray::fromStringList(commaValues(text))}});
        });
        connect(url, &QLineEdit::textChanged, this, [this](const QString &text) {
            apply({{QStringLiteral("hyperLink"), text}});
        });
        connect(imageUrl, &QLineEdit::textChanged, this, [this](const QString &text) {
            if (refreshing || boundId.isEmpty() || (!currentImage && text.isEmpty())) return;
            apply({{QStringLiteral("image"), QJsonObject{{QStringLiteral("url"), text},
                {QStringLiteral("width"), currentImage ? currentImage->width : 0},
                {QStringLiteral("height"), currentImage ? currentImage->height : 0}}}});
        });
        connect(controller, &MindMapController::selectionChanged, this, [this] { refresh(); });
        connect(controller, &MindMapController::documentChanged, this, [this] { refresh(); });
        connect(qApp, &QApplication::focusChanged, this, [this] { pendingColorRow = 0; });
        for (auto *button : {textColor, fillColor}) button->installEventFilter(this);
        for (auto *button : palette->findChildren<QToolButton *>()) button->installEventFilter(this);
        fontSize->view()->installEventFilter(this);
        if (separated) installEventFilter(this);
        host->installEventFilter(this);
        view->installEventFilter(this);
        view->viewport()->installEventFilter(this);
        hide();
    }
    void ensureNoteEditor() {
        if (note) return;
        note = editor->createNoteEditor(body);
        note->setObjectName(QStringLiteral("nodeNote"));
        note->setAccessibleName(tr("Note"));
        note->setPlaceholderText(tr("Add a note"));
        note->setTabChangesFocus(true);
        note->setMinimumHeight(78);
        note->setMaximumHeight(100);
        auto *noteLabel = new QLabel(tr("&Note"), body);
        noteLabel->setBuddy(note);
        fields->addRow(noteLabel, note);
        connect(note, &QPlainTextEdit::textChanged, this, [this] {
            apply({{QStringLiteral("note"), note->toPlainText()}});
        });
        const QSignalBlocker blocker(note);
        note->setPlainText(controller->nodeProperties(controller->selectedNodeId()).note);
        updateEditability();
    }
    void setSeparated(bool separate) {
        if (separated == separate || !editor) return;
        const QPointer<NodePropertiesPanel> guard(this);
        relocating = true;
        separated = separate;
        if (separated) installEventFilter(this);
        else removeEventFilter(this);
        pendingColorRow = 0;
        collapseShortcut->setEnabled(!separated);
        hide();
        if (!guard || !editor) return;
        // The host has released its borrowed binding before either reparenting.
        setParent(editor);
        if (!guard) return;
        toggle->setVisible(!separated);
        if (!guard) return;
        {
            const QSignalBlocker blocker(toggle);
            toggle->setChecked(separated || embeddedExpanded);
        }
        if (separated) {
            title->show();
            subtitle->show();
            scroll->show();
            heading->layout()->setContentsMargins(12, 8, 8, 9);
        }
        relocating = false;
        // A pending first presentation also covers a currently hidden editor.
        suppressPlacementReveal = !separated;
        reposition();
    }
    void collapse() {
        if (separated) return;
        const QPointer<NodePropertiesPanel> guard(this);
        toggle->setChecked(false);
        if (guard && view) view->focusCanvas();
    }
    void updateEditability() {
        const bool value = !canEdit();
        body->setEnabled(!boundId.isEmpty());
        if (value) {
            pendingColorRow = 0;
            fontSize->hidePopup();
            icons->dismissPopup();
        }
        fontSize->setEnabled(!value);
        for (auto *button : {bold, italic, reset, textColor, fillColor}) button->setEnabled(!value);
        palette->setEnabled(!value);
        for (auto *input : {tags, static_cast<QLineEdit *>(icons), url, imageUrl}) input->setReadOnly(value);
        if (note) note->setReadOnly(value);
        updateUrlActionState();
    }
    void setUrlAction(QAction *action) {
        if (urlAction == action) return;
        disconnect(urlActionDestroyed);
        disconnect(urlActionChanged);
        if (urlAction) urlActionButton->removeAction(urlAction);
        urlAction = action;
        urlActionButton->setDefaultAction(action);
        urlActionButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
        if (action) {
            urlActionDestroyed = connect(action, &QObject::destroyed, this, [this] {
                disconnect(urlActionChanged);
                urlAction.clear();
                urlActionButton->setDefaultAction(nullptr);
                urlActionButton->setIcon(QIcon());
                urlActionButton->setToolTip(QString());
                urlActionButton->setText(QString());
                urlActionButton->setVisible(false);
                updateUrlActionState();
                reposition();
            });
            urlActionChanged = connect(action, &QAction::changed, this, [this] {
                updateUrlActionState();
            });
            urlActionButton->setVisible(true);
        } else {
            urlActionButton->setIcon(QIcon());
            urlActionButton->setToolTip(QString());
            urlActionButton->setText(QString());
            urlActionButton->setVisible(false);
        }
        updateUrlActionState();
        reposition();
    }
    void updateUrlActionState() {
        urlActionButton->setEnabled(urlAction && urlAction->isEnabled() && canEdit());
    }
    enum class Action { ToggleBold, ToggleItalic, ResetStyle, TextColor, FillColor, Note, ToggleProperties };
    void activate(Action action) {
        if (!editor || !controller || !editor->isEnabled() ||
            (action == Action::ToggleProperties ? separated : controller->isReadOnly() || controller->topicOnly())) return;
        const QPointer<NodePropertiesPanel> guard(this);
        refresh();
        if (!guard || boundId.isEmpty()) return;
        QWidget *target = nullptr;
        switch (action) {
        case Action::ToggleBold:
            applyStyle({{QStringLiteral("fontWeight"), bold->isChecked() ? QStringLiteral("normal") : QStringLiteral("bold")}});
            return;
        case Action::ToggleItalic:
            applyStyle({{QStringLiteral("fontStyle"), italic->isChecked() ? QStringLiteral("normal") : QStringLiteral("italic")}});
            return;
        case Action::ResetStyle: reset->click(); return;
        case Action::ToggleProperties:
            toggle->click();
            if (guard && view) view->focusCanvas();
            return;
        case Action::TextColor: target = textColor; break;
        case Action::FillColor: target = fillColor; break;
        case Action::Note: ensureNoteEditor(); target = note; break;
        }
        if (!separated) {
            toggle->setChecked(true);
            if (!guard) return;
            reposition();
            if (!guard) return;
        }
        layout()->activate();
        body->layout()->activate();
        if (scroll->layout()) scroll->layout()->activate();
        scroll->ensureWidgetVisible(target);
        if (action == Action::TextColor) textColor->setChecked(true);
        else if (action == Action::FillColor) fillColor->setChecked(true);
        if (!isVisible() || !isEnabled() || !target->isVisible() || !target->isEnabled()) return;
        target->setFocus(Qt::OtherFocusReason);
    }
protected:
    void showEvent(QShowEvent *event) override {
        ensureNoteEditor();
        QFrame::showEvent(event);
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (relocating) return false;
        if (event->type() == QEvent::FocusOut || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::Hide)
            pendingColorRow = 0;
        if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (watched == fontSize->view() && fontSize->view()->isVisible() &&
                key->key() == Qt::Key_Escape) {
                if (event->type() == QEvent::KeyPress) fontSize->hidePopup();
                event->accept();
                return true;
            }
            const auto modifiers = key->modifiers() & ~Qt::KeypadModifier;
            const int digit = key->key() - Qt::Key_0;
            if (modifiers != Qt::NoModifier || digit < 0 || digit > 9) {
                pendingColorRow = 0;
            } else if ((watched == editor || watched == this) && event->type() == QEvent::KeyPress) {
                // Only unhandled child keys reach the editor/panel; shortcuts and inputs win.
                if (!canEdit() || !isVisible() || !isEnabled() || (!separated && !toggle->isChecked())) {
                    pendingColorRow = 0;
                    return false;
                }
                key->accept();
                if (key->isAutoRepeat()) return true;
                if (pendingColorRow == 0) {
                    if (digit >= 1 && digit <= 4) pendingColorRow = digit;
                    return true;
                }
                const int row = pendingColorRow;
                pendingColorRow = 0;
                if (digit >= 1 && digit <= 6) {
                    const int index = (row - 1) * 6 + digit - 1;
                    palette->activateIndex(index);
                    // Applying a color may synchronously destroy the editor.
                }
                return true;
            }
        }
        // Color controls do not drive the card's geometry or font refresh.
        if (qobject_cast<QToolButton *>(watched) && watched != reset) return false;
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::Move:
        case QEvent::Show:
        case QEvent::LayoutRequest:
        case QEvent::StyleChange:
            reposition();
            break;
        case QEvent::PaletteChange:
            if (watched == reset) reset->setIcon(QIcon(new RotateCcwIconEngine(reset->palette())));
            break;
        case QEvent::FontChange:
            refresh();
            break;
        default:
            break;
        }
        return QFrame::eventFilter(watched, event);
    }
private:
    QPointer<MindMapEditor> editor;
    QPointer<MindMapView> view;
    QPointer<MindMapController> controller;
    bool separated;
    bool embeddedExpanded = false;
    bool relocating = false;
    bool suppressPlacementReveal = false;
    QShortcut *collapseShortcut;
    QWidget *heading, *body;
    QLabel *title, *subtitle;
    QScrollArea *scroll;
    QComboBox *fontSize;
    QToolButton *toggle, *bold, *italic, *reset, *textColor, *fillColor, *urlActionButton;
    QPointer<QAction> urlAction;
    QMetaObject::Connection urlActionDestroyed;
    QMetaObject::Connection urlActionChanged;
    QLineEdit *tags, *url, *imageUrl;
    EmojiLineEdit *icons;
    QFormLayout *fields;
    QPlainTextEdit *note = nullptr;
    NodeColorPalette *palette;
    QString boundId;
    QString presentedNodeId;
    bool presentedExpanded = false;
    bool repositioning = false;
    NodeStyle currentStyle;
    std::optional<NodeImage> currentImage;
    int pendingColorRow = 0;
    bool refreshing = false;
    QString colorKey() const {
        return fillColor->isChecked() ? QStringLiteral("background") : QStringLiteral("color");
    }
    bool canEdit() const {
        return editor && controller && editor->isEnabled() && !controller->isReadOnly() && !controller->topicOnly() &&
            !boundId.isEmpty() && boundId == controller->selectedNodeId();
    }
    void applyStyle(const QJsonObject &style) {
        apply({{QStringLiteral("style"), style}});
    }
    void apply(const QJsonObject &patch) {
        if (refreshing) return;
        if (!canEdit()) { refresh(); return; }
        const QString id = boundId;
        const QByteArray json = QJsonDocument(patch).toJson(QJsonDocument::Compact);
        const QPointer<NodePropertiesPanel> guard(this);
        controller->updateNodeProperties(id, json);
        // Re-read even after a no-op or a nested load/new from a host signal handler.
        if (guard) refresh();
    }
    void refreshColors() {
        pendingColorRow = 0;
        const QColor color = fillColor->isChecked() ? currentStyle.backgroundColor : currentStyle.textColor;
        palette->setColor(color, fillColor->isChecked() ? tr("Use the default fill") : tr("Use the default text color"));
    }
    void refresh() {
        if (relocating || !controller || !editor) return;
        const QPointer<NodePropertiesPanel> lifetime(this);
        const auto properties = controller->nodeProperties(controller->selectedNodeId());
        if (!lifetime) return;
        const bool sameNode = properties.id.isEmpty() == false && properties.id == boundId;
        const QScopedValueRollback<bool> guard(refreshing, true);
        boundId = properties.id;
        currentStyle = properties.style;
        currentImage = properties.image;
        subtitle->setText(properties.topic);
        subtitle->setToolTip(QStringLiteral("<qt>%1</qt>").arg(properties.topic.toHtmlEscaped()));
        auto refreshList = [this, sameNode](QLineEdit *input, const QStringList &values) {
            const QString text = values.join(QStringLiteral(", "));
            if (!sameNode || (commaValues(input->text()) != values && input->text() != text)) {
                if (input == icons) icons->dismissPopup();
                const QSignalBlocker blocker(input);
                input->setText(text);
            }
        };
        refreshList(tags, properties.tags);
        refreshList(icons, properties.icons);
        if (!sameNode || url->text() != properties.hyperlink) {
            const QSignalBlocker blocker(url);
            url->setText(properties.hyperlink);
        }
        const QString imageText = currentImage ? currentImage->url : QString();
        if (!sameNode || imageUrl->text() != imageText) {
            const QSignalBlocker blocker(imageUrl);
            imageUrl->setText(imageText);
        }
        if (note && (!sameNode || note->toPlainText() != properties.note)) {
            const QSignalBlocker blocker(note);
            note->setPlainText(properties.note);
        }
        syncFontSize(fontSize, properties.style.fontSize);
        {
            const QSignalBlocker blocker(bold);
            bold->setChecked(properties.style.bold.value_or(properties.treeRoot));
            bold->setToolTip(properties.style.bold.has_value()
                ? tr("Explicit font weight; Reset appearance restores the default")
                : tr("Default font weight for this node"));
        }
        {
            const QSignalBlocker blocker(italic);
            italic->setChecked(properties.style.italic.value_or(view && view->font().italic()));
            italic->setToolTip(properties.style.italic.has_value()
                ? tr("Explicit font style; Reset appearance restores the default")
                : tr("Default font style for this node"));
        }
        refreshColors();
        updateEditability();
        reposition();
    }
    void reposition() {
        if (separated || relocating || repositioning) return;
        const QPointer<NodePropertiesPanel> lifetime(this);
        repositioning = true;
        const auto guard = qScopeGuard([lifetime] { if (lifetime) lifetime->repositioning = false; });
        const bool wasVisible = isVisible();
        if (!view || !editor || !controller || boundId.isEmpty()) {
            presentedNodeId.clear();
            presentedExpanded = false;
            hide();
            return;
        }
        const QRect viewport(view->viewport()->mapTo(editor, QPoint()), view->viewport()->size());
        const QRect available = viewport.intersected(editor->rect()).adjusted(12, 12, -12, -12);
        if (available.isEmpty()) {
            presentedNodeId.clear();
            presentedExpanded = false;
            hide();
            return;
        }
        const bool expanded = toggle->isChecked();
        const bool reveal = !suppressPlacementReveal && expanded &&
            (!wasVisible || boundId != presentedNodeId || !presentedExpanded);
        title->setVisible(expanded);
        subtitle->setVisible(expanded);
        scroll->setVisible(expanded);
        heading->layout()->setContentsMargins(expanded ? QMargins(12, 8, 8, 9) : QMargins());
        toggle->setArrowType(expanded ? Qt::UpArrow : Qt::DownArrow);
        const QString action = expanded ? tr("Collapse node properties") : tr("Expand node properties");
        toggle->setToolTip(action);
        toggle->setAccessibleName(action);
        heading->layout()->activate();
        layout()->activate();
        const QSize header = heading->sizeHint();
        const int width = qMin(expanded ? 300 : header.width() + 2, available.width());
        const int height = qMin(header.height() + (expanded ? body->sizeHint().height() : 0) + 2, available.height());
        setGeometry(available.right() - width + 1, available.top(), width, height);
        if (!lifetime) return;
        show();
        if (!lifetime) return;
        raise();
        if (!lifetime || !isVisible() || !view || !view->isVisible()) return;
        presentedNodeId = boundId;
        presentedExpanded = expanded;
        suppressPlacementReveal = false;
        if (reveal && !controller->isRestoringHistory()) {
            const QString id = boundId;
            if (!id.isEmpty() && id == controller->selectedNodeId()) {
                view->ensureNodeVisible(id, QRect(view->viewport()->mapFromGlobal(mapToGlobal(QPoint())), size()));
            }
        }
    }
};
class MindMapEditor::Private : public QObject {
    Q_DECLARE_TR_FUNCTIONS(m3::qt::MindMapEditor)
public:
    MindMapEditor *host;
    EditorConfig config;
    MindMapView *view;
    QPointer<QWidget> canvasViewport;
    MindMapController *controller;
    bool shuttingDown = false;
    bool widgetUpdateScheduled = false, widgetRefreshRequested = false;
    bool widgetWaitingForGesture = false;
    quint64 widgetGeneration = 0, widgetAttemptDocument = 0;
    SelectionWidgetKey widgetAttempt, publishedWidgetKey;
    QPointer<QWidget> publishedWidget;
    QHash<QAction *, QList<QKeySequence>> canvasBindings;
    bool canvasBindingsSuspended = false;
    void updateCanvasBindings() {
        if (shuttingDown) return;
        const bool suspended = topicEditing || view->selectionWidgetHasFocus();
        if (canvasBindingsSuspended == suspended) { updateNodeActivation(); return; }
        canvasBindingsSuspended = suspended;
        const QPointer<MindMapEditor> guard(host);
        for (auto it = canvasBindings.cbegin(); it != canvasBindings.cend(); ++it) {
            it.key()->setShortcuts(suspended || (it.key() == toggleProperties && config.separateNodePropertiesPanel)
                ? QList<QKeySequence>{} : it.key() == toggleProperties ? config.shortcuts.toggleProperties : it.value());
            if (!guard) return;
        }
        updateNodeActivation();
    }
    SelectionWidgetKey selectedWidgetKey() const {
        const QString link = controller->selectedLinkId();
        if (!link.isEmpty()) return {SelectionWidgetKind::Link, link};
        const QString node = controller->selectedNodeId();
        return node.isEmpty() ? SelectionWidgetKey{} : SelectionWidgetKey{SelectionWidgetKind::Node, node};
    }
    void publishWidget(const SelectionWidgetKey &key, QWidget *widget) {
        if (key.kind == SelectionWidgetKind::Node) emit host->nodeWidgetChanged(key.id, widget);
        else if (key.kind == SelectionWidgetKind::Link) emit host->linkWidgetChanged(key.id, widget);
    }
    void scheduleSelectionWidget() {
        if (shuttingDown || widgetUpdateScheduled) return;
        widgetUpdateScheduled = true;
        QTimer::singleShot(0, this, [this] { updateSelectionWidget(); });
    }
    void requestSelectionWidgetRefresh(SelectionWidgetKind kind) {
        if (shuttingDown || selectedWidgetKey().kind != kind) return;
        ++widgetGeneration;
        widgetRefreshRequested = true;
        // Invalidate immediately, even while a child event is still unwinding.
        const QPointer<MindMapEditor> guard(host);
        view->retireSelectionWidget();
        if (guard) scheduleSelectionWidget();
    }
    void updateSelectionWidget() {
        widgetUpdateScheduled = false;
        if (shuttingDown) return;
        const QPointer<MindMapEditor> guard(host);
        // A canvas press must reach its release before a new child can receive input.
        // The release schedules us again; no polling or nested event loop is used.
        if (view->hasNativeGesture()) { widgetWaitingForGesture = true; return; }
        widgetWaitingForGesture = false;
        if (publishedWidgetKey.kind != SelectionWidgetKind::None &&
            (!view->selectionWidget() || publishedWidget != view->selectionWidget())) {
            const SelectionWidgetKey retired = std::move(publishedWidgetKey);
            publishedWidgetKey = {};
            publishedWidget.clear();
            publishWidget(retired, nullptr);
            if (!guard) return;
        }
        const SelectionWidgetKey key = selectedWidgetKey();
        const quint64 document = controller->documentGeneration();
        const quint64 generation = widgetGeneration;
        const bool recreate = widgetRefreshRequested || key != widgetAttempt || document != widgetAttemptDocument;
        widgetRefreshRequested = false;
        if (recreate) {
            view->retireSelectionWidget();
            if (!guard) return;
            if (publishedWidgetKey.kind != SelectionWidgetKind::None) {
                const SelectionWidgetKey retired = std::move(publishedWidgetKey);
                publishedWidgetKey = {};
                publishedWidget.clear();
                publishWidget(retired, nullptr);
                if (!guard) return;
            }
            if (generation != widgetGeneration || document != controller->documentGeneration() || key != selectedWidgetKey()) {
                scheduleSelectionWidget();
                return;
            }
            widgetAttempt = key;
            widgetAttemptDocument = document;
            if (key.kind != SelectionWidgetKind::None) {
                const quint64 revision = controller->revision();
                const QPointer<QWidget> candidate = key.kind == SelectionWidgetKind::Node
                    ? host->createNodeWidget(key.id) : host->createLinkWidget(key.id);
                // A returned foreign/shared input is never ours to destroy.
                const bool adoptable = candidate && !candidate->parentWidget() && !candidate->graphicsProxyWidget();
                if (!guard || generation != widgetGeneration || document != controller->documentGeneration() ||
                    revision != controller->revision() || key != selectedWidgetKey()) {
                    if (adoptable) { candidate->deleteLater(); candidate->hide(); }
                    if (guard) {
                        widgetAttempt = {};
                        scheduleSelectionWidget();
                    }
                    return;
                }
                if (candidate && (!adoptable || candidate->isVisible())) {
                    qWarning("%s must return a new hidden parentless, unembedded QWidget",
                             key.kind == SelectionWidgetKind::Node ? "createNodeWidget" : "createLinkWidget");
                    if (adoptable) { candidate->deleteLater(); candidate->hide(); }
                    if (!guard) return;
                } else if (candidate) {
                    view->setSelectionWidget(key, candidate);
                    if (!guard) return;
                    if (generation != widgetGeneration || document != controller->documentGeneration() || key != selectedWidgetKey()) {
                        widgetAttempt = {};
                        view->retireSelectionWidget();
                        if (guard) scheduleSelectionWidget();
                        return;
                    }
                }
            }
        }
        view->measureSelectionWidget();
        if (!guard) return;
        if (generation != widgetGeneration || document != controller->documentGeneration() || key != selectedWidgetKey()) {
            scheduleSelectionWidget();
            return;
        }
        if (auto *widget = view->selectionWidget(); widget && publishedWidget != widget) {
            publishedWidgetKey = key;
            publishedWidget = widget;
            publishWidget(key, widget);
        }
    }
    QLabel *error;
    QAction *addChild, *addSibling, *addSiblingBefore, *editSelection, *deleteSelection, *toggleExpanded, *move, *up, *down;
    QAction *rootSelection, *clearSelectionAction, *editLink, *toggleProperties, *copySelection, *pasteSelection;
    QAction *addOrphan, *detachNode;
    QAction *undoAction, *redoAction;
    QAction *activateNodeAction = nullptr;
    QAction *boldAction = nullptr, *italicAction = nullptr;
    QList<QAction *> nodeNavigation;
    QPointer<NodePropertiesPanel> properties;
    bool changingPropertiesPlacement = false;
    bool requestedSeparateProperties = false;
    bool topicEditing = false;
    QList<QAction *> nodeEditingActions;
    QList<QAction *> toolbarFormattingActions;
    FontSizeAction *fontSizeAction = nullptr;
    quint64 formattingEpoch = 0;
    struct FormattingBinding { quint64 epoch = 0; QString node; };
    struct FormattingPopup {
        QAction *action = nullptr;
        QMenu *menu = nullptr;
        QWidget *content = nullptr;
        FormattingBinding binding;
        QList<QPointer<QWidget>> presenters;
    };
    FormattingPopup textPopup, fillPopup, iconsPopup, tagsPopup;
    EmojiLineEdit *toolbarIcons = nullptr;
    QLineEdit *popupTags = nullptr;
    QList<FormattingPopup *> formattingPopups;
    NodeColorPalette *textPalette = nullptr, *fillPalette = nullptr;
    std::optional<QString> selectedInputText() const {
        QWidget *focus = QApplication::focusWidget();
        if (view->selectionWidgetHasFocus()) focus = view->selectionWidget()->focusWidget();
        if (focus && (host->isAncestorOf(focus) || view->ownsSelectionWidgetObject(focus) || (properties && properties->isAncestorOf(focus)))) {
            for (auto *input = focus; input && input != host && input != properties; input = input->parentWidget()) {
                if (const auto *line = qobject_cast<QLineEdit *>(input)) return line->selectedText();
                if (const auto *plain = qobject_cast<QPlainTextEdit *>(input))
                    return plain->textCursor().selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
                if (const auto *text = qobject_cast<QTextEdit *>(input))
                    return text->textCursor().selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
            }
        }
        return std::nullopt;
    }
    bool canEditNode() const {
        return host->isEnabled() && !view->selectionWidgetHasFocus() && !controller->isReadOnly() && !controller->selectedNodeId().isEmpty();
    }
    bool canActivateNode() const {
        return canvasViewport && host->isEnabled() && host->isVisible() && view->isEnabled() && view->isVisible() &&
            canvasViewport->isEnabled() && canvasViewport->isVisible() && !topicEditing && !view->selectionWidgetHasFocus() &&
            !controller->selectedNodeId().isEmpty();
    }
    void updateNodeActivation() {
        if (activateNodeAction) activateNodeAction->setEnabled(canActivateNode());
    }
    bool canFormat() const { return canEditNode() && !controller->topicOnly(); }
    FormattingBinding formattingBinding() const {
        return {formattingEpoch, controller->selectedNodeId()};
    }
    bool validNodeBinding(const FormattingBinding &binding) const {
        return binding.epoch == formattingEpoch && !binding.node.isEmpty() &&
            binding.node == controller->selectedNodeId() && canEditNode();
    }
    bool validBinding(const FormattingBinding &binding) const {
        return validNodeBinding(binding) && !controller->topicOnly();
    }
    enum class NodeField { Tags, Icons, Url, Image, Note };
    void editNodeField(NodeField field, const FormattingBinding &binding,
                       std::optional<QPoint> position = {}) {
        if (!validBinding(binding)) return;
        switch (field) {
        case NodeField::Tags:
        case NodeField::Icons: {
            if (!position) position = view->nodePopupPosition(binding.node);
            if (!position) return;
            auto *menu = field == NodeField::Tags ? tagsPopup.menu : iconsPopup.menu;
            menu->popup(*position);
            return;
        }
        case NodeField::Url: host->onAddUrl(binding.node); return;
        case NodeField::Image: host->onAddImage(binding.node); return;
        case NodeField::Note: host->onEditNote(binding.node); return;
        }
    }
    void invalidateFormatting() {
        ++formattingEpoch;
        const QPointer<MindMapEditor> guard(host);
        if (fontSizeAction) fontSizeAction->hidePopups();
        if (!guard) return;
        for (auto *popup : formattingPopups) {
            popup->binding = {};
            popup->content->setEnabled(false);
            popup->menu->hide();
            if (!guard) return;
        }
    }
    void rememberPresenters(FormattingPopup &popup) {
        popup.presenters.clear();
        if (!popup.action) return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const auto associated = popup.action->associatedObjects();
#else
        const auto associated = popup.action->associatedWidgets();
#endif
        for (auto *object : associated) {
            auto *widget = qobject_cast<QWidget *>(object);
            if (!widget || !widget->isVisible()) continue;
            for (; widget; widget = widget->parentWidget()) {
                if ((qobject_cast<QToolBar *>(widget) || (widget->isWindow() && !qobject_cast<QMenu *>(widget))) &&
                    !popup.presenters.contains(widget)) popup.presenters.append(widget);
            }
        }
    }
    void preparePopup(FormattingPopup &popup) {
        popup.content->setEnabled(false);
        popup.binding = {};
        const FormattingBinding binding = formattingBinding();
        const QPointer<MindMapEditor> guard(host);
        const QPointer<QMenu> menu(popup.menu);
        const bool committed = validBinding(binding) && host->commitActiveEdit();
        if (!guard || !menu) return;
        if (!committed || !validBinding(binding)) {
            const QPointer<QWidget> rejectedInput(committed ? nullptr : view->focusWidget());
            QTimer::singleShot(0, menu, [guard, menu, rejectedInput] {
                if (menu) menu->hide();
                if (guard && rejectedInput && rejectedInput->isVisible() && guard->window()->isActiveWindow())
                    rejectedInput->setFocus(Qt::OtherFocusReason);
            });
            syncFormatting();
            return;
        }
        popup.binding = binding;
        syncFormatting();
        if (!guard || !menu) return;
        if (!validBinding(binding)) { menu->hide(); return; }
        rememberPresenters(popup);
        QLineEdit *input = &popup == &iconsPopup ? toolbarIcons : (&popup == &tagsPopup ? popupTags : nullptr);
        if (input) {
            const QSignalBlocker blocker(input);
            QString text = input->text();
            if (!text.isEmpty() && !text.trimmed().endsWith(QLatin1Char(','))) text += QStringLiteral(", ");
            input->setText(text);
            input->setCursorPosition(text.size());
        }
        if (&popup == &iconsPopup) {
            const QSize available = menu->screen()->availableGeometry().size();
            toolbarIcons->pickerWidget()->setFixedSize(qMax(1, qMin(420, available.width() - 24)),
                qMax(1, qMin(360, available.height() - toolbarIcons->sizeHint().height() - 32)));
            const QPointer<QWidget> ancestor = QApplication::activePopupWidget();
            if ((menu->windowFlags() & Qt::WindowType_Mask) == Qt::Tool && ancestor && ancestor != menu) {
                // QMenu's submenu-opening stack still uses its parent after aboutToShow.
                // Transfer only after it unwinds, then release the ancestor's keyboard
                // grab and prepare the same bound node as an independent input menu.
                QTimer::singleShot(0, menu, [this, guard, menu, ancestor, binding] {
                    if (!guard || !menu || !menu->isVisible() || !validBinding(binding)) return;
                    const QPoint anchor = menu->pos();
                    if (ancestor) ancestor->hide();
                    if (guard && menu && validBinding(binding)) menu->popup(anchor);
                });
                return; // Reject input during the popup-stack transfer.
            }
        }
        popup.content->setEnabled(true);
    }
    void connectPopup(FormattingPopup &popup, const char *name, const char *label = nullptr) {
        if (label) {
            popup.action = new QAction(QCoreApplication::translate("m3::qt::NodePropertiesPanel", label), host);
            popup.action->setObjectName(QString::fromLatin1(name));
            popup.action->setToolTip(popup.action->text());
            popup.action->setMenu(popup.menu);
            toolbarFormattingActions.append(popup.action);
        }
        popup.menu->setObjectName(QString::fromLatin1(name) + QStringLiteral("Menu"));
        popup.content->setEnabled(false);
        auto *contentAction = new QWidgetAction(popup.menu);
        contentAction->setDefaultWidget(popup.content);
        popup.menu->addAction(contentAction);
        formattingPopups.append(&popup);
        QObject::connect(popup.menu, &QMenu::aboutToShow, host, [this, &popup] { preparePopup(popup); });
        QObject::connect(popup.menu, &QMenu::aboutToHide, host, [&popup] {
            popup.binding = {};
            popup.content->setEnabled(false);
            popup.presenters.clear();
        });
    }
    void applyPopup(FormattingPopup &popup, const QJsonObject &patch, bool closeAfterApply) {
        if (!popup.menu->isVisible() || !popup.content->isEnabled() || !validBinding(popup.binding)) return;
        const FormattingBinding binding = popup.binding;
        const QPointer<MindMapEditor> guard(host);
        const QPointer<QMenu> menu(popup.menu);
        const QByteArray json = QJsonDocument(patch).toJson(QJsonDocument::Compact);
        const bool applied = controller->updateNodeProperties(binding.node, json);
        if (!guard || !menu) return;
        syncFormatting();
        if (!guard || !menu || !applied || !validBinding(binding) || !closeAfterApply) return;
        menu->hide();
        if (guard && host->window()->isActiveWindow()) view->focusCanvas();
    }
    void createColorPopup(FormattingPopup &popup, const char *name, const char *label,
                          const QString &prefix, const QString &key, NodeColorPalette *&palette) {
        auto *menu = new ColorMenu(host);
        popup.menu = menu;
        palette = new NodeColorPalette(menu, prefix, [this, &popup, key](const QJsonValue &color) {
            applyPopup(popup, {{QStringLiteral("style"), QJsonObject{{key, color}}}}, true);
        });
        menu->palette = palette;
        popup.content = palette;
        connectPopup(popup, name, label);
    }
    void createIconsPopup() {
        auto *menu = new InputMenu(host);
        iconsPopup.menu = menu;
        auto *content = new QWidget(menu);
        auto *layout = new QVBoxLayout(content);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(6);
        toolbarIcons = new EmojiLineEdit(content, EmojiLineEdit::PickerMode::Embedded);
        toolbarIcons->setObjectName(QStringLiteral("toolbarNodeIcons"));
        toolbarIcons->setAccessibleName(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Icons"));
        toolbarIcons->setPlaceholderText(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Search emoji names or paste emoji"));
        layout->addWidget(toolbarIcons);
        layout->addWidget(toolbarIcons->pickerWidget(), 1);
        menu->input = toolbarIcons;
        iconsPopup.content = content;
        connectPopup(iconsPopup, "iconsPopup", "Icons");
        QObject::connect(toolbarIcons, &QLineEdit::textChanged, host, [this](const QString &text) {
            applyPopup(iconsPopup, {{QStringLiteral("icons"), QJsonArray::fromStringList(commaValues(text))}}, false);
        });
    }
    void createTagsPopup() {
        auto *menu = new InputMenu(host);
        tagsPopup.menu = menu;
        auto *content = new QWidget(menu);
        auto *layout = new QVBoxLayout(content);
        layout->setContentsMargins(8, 8, 8, 8);
        popupTags = new TagLineEdit(content, controller, [this](const QJsonObject &patch) {
            applyPopup(tagsPopup, patch, false);
        });
        popupTags->setObjectName(QStringLiteral("popupNodeTags"));
        popupTags->setAccessibleName(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Tags"));
        popupTags->setPlaceholderText(QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Separate with commas"));
        popupTags->setMinimumWidth(280);
        layout->addWidget(popupTags);
        menu->input = popupTags;
        tagsPopup.content = content;
        connectPopup(tagsPopup, "tagsPopup");
        QObject::connect(popupTags, &QLineEdit::returnPressed, host, [this] {
            applyPopup(tagsPopup, {{QStringLiteral("tags"), QJsonArray::fromStringList(commaValues(popupTags->text()))}}, true);
        });
    }
    void applyFontSize(qreal size) {
        const FormattingBinding binding = formattingBinding();
        const QPointer<MindMapEditor> guard(host);
        if (!validBinding(binding)) { syncFormatting(); return; }
        const bool committed = host->commitActiveEdit();
        if (!guard) return;
        if (!committed || !validBinding(binding)) { syncFormatting(); return; }
        const QJsonObject style{{QStringLiteral("fontSize"), size > 0 ? QJsonValue(size) : QJsonValue(QJsonValue::Null)}};
        const QByteArray patch = QJsonDocument(QJsonObject{{QStringLiteral("style"), style}}).toJson(QJsonDocument::Compact);
        controller->updateNodeProperties(binding.node, patch);
        if (guard) syncFormatting();
    }
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (shuttingDown) return false;
        if (event->type() == QEvent::Shortcut && canvasBindings.contains(qobject_cast<QAction *>(watched)) &&
            view->selectionWidgetHasFocus()) return true;
        if (view->ownsSelectionWidgetObject(watched) &&
            (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Resize ||
             event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange ||
             event->type() == QEvent::ContentsRectChange)) scheduleSelectionWidget();
        const QPointer<MindMapEditor> guard(host);
        if ((watched == host || watched == view || watched == canvasViewport) &&
            (event->type() == QEvent::Show || event->type() == QEvent::Hide ||
             event->type() == QEvent::EnabledChange)) updateNodeActivation();
        if (watched == host) {
            if (event->type() == QEvent::Hide) invalidateFormatting();
            else if (event->type() == QEvent::EnabledChange) {
                invalidateFormatting();
                if (guard) updateActions();
            }
        } else if (event->type() == QEvent::Hide || event->type() == QEvent::Close || event->type() == QEvent::Destroy) {
            for (const auto *popup : formattingPopups) {
                bool presenting = false;
                for (const auto &presenter : popup->presenters) {
                    if (presenter.data() == watched) { presenting = true; break; }
                }
                if (presenting) { invalidateFormatting(); break; }
            }
        }
        return false;
    }
    enum class TopicOperation { Child, SiblingAfter, SiblingBefore };
    enum class Navigation { Parent, Child, PreviousSibling, NextSibling };
    QString shortcutHelpText;
    bool shortcutHelpDirty = false;
    QPointer<ShortcutHelpPopup> helpPopup;
    QPointer<QDialog> mutationDialog;
    void updateShortcutHelp() {
        // A placement change during a draft waits until the action bindings are restored.
        if (!shortcutHelpDirty || topicEditing) return;
        shortcutHelpDirty = false;
        shortcutHelpText = shortcutHelp();
        if (helpPopup) helpPopup->setHelpText(shortcutHelpText);
    }
    void showHelp() {
        const QPointer<MindMapEditor> guard(host);
        updateShortcutHelp();
        if (!guard) return;
        if (!helpPopup) helpPopup = new ShortcutHelpPopup(host, view, shortcutHelpText);
        const QRect available = view->screen()->availableGeometry().adjusted(12, 12, -12, -12);
        const QSize size(qMin(640, available.width()), qMin(640, available.height()));
        const QPoint center = view->viewport()->mapToGlobal(view->viewport()->rect().center());
        helpPopup->resize(size);
        helpPopup->move(qBound(available.left(), center.x() - size.width() / 2, available.right() - size.width() + 1),
                        qBound(available.top(), center.y() - size.height() / 2, available.bottom() - size.height() + 1));
        helpPopup->show();
        helpPopup->raise();
        helpPopup->setFocus(Qt::PopupFocusReason);
    }
    QString shortcutHelp() const {
        auto row = [](const QString &label, const QList<QKeySequence> &bindings) {
            QStringList keys;
            for (const auto &binding : bindings)
                if (!binding.isEmpty()) keys.append(binding.toString(QKeySequence::NativeText).toHtmlEscaped());
            const QString value = keys.isEmpty() ? tr("Unassigned").toHtmlEscaped()
                : QStringLiteral("<b>%1</b>").arg(keys.join(QStringLiteral("<br>")));
            return QStringLiteral("<tr><td valign=top><nobr>%1</nobr></td><td valign=top><nobr>%2</nobr></td></tr>")
                .arg(value, label.toHtmlEscaped());
        };
        auto section = [](const QString &title, const QString &rows) {
            return QStringLiteral("<p><b>%1</b></p><table cellspacing=4>%2</table>")
                .arg(title.toHtmlEscaped(), rows);
        };
        QString canvas, nodes;
        for (auto *action : view->actions()) {
            if (config.separateNodePropertiesPanel && action == toggleProperties) continue;
            auto &rows = nodeEditingActions.contains(action) ? nodes : canvas;
            rows += row(action->text(), action->shortcuts());
        }
        QString inlineEdit = row(tr("Apply changes"), config.shortcuts.acceptTopic);
        inlineEdit += row(tr("Discard changes"), {QKeySequence(Qt::Key_Escape)});
        QList<QKeySequence> newlines;
        for (const auto &newline : {QKeySequence(Qt::SHIFT | Qt::Key_Return), QKeySequence(Qt::SHIFT | Qt::Key_Enter)}) {
            bool accepts = false;
            for (const auto &binding : config.shortcuts.acceptTopic)
                if (!binding.isEmpty() && binding[0] == newline[0]) { accepts = true; break; }
            if (!accepts) newlines.append(newline);
        }
        if (!newlines.isEmpty()) inlineEdit += row(tr("Insert a line break"), newlines);
        QString emoji = row(tr("Move left / down / up / right"),
            {QKeySequence(Qt::CTRL | Qt::Key_H), QKeySequence(Qt::CTRL | Qt::Key_J),
             QKeySequence(Qt::CTRL | Qt::Key_K), QKeySequence(Qt::CTRL | Qt::Key_L)});
        emoji += row(tr("Select previous / next emoji"), {QKeySequence(Qt::Key_Up), QKeySequence(Qt::Key_Down)});
        emoji += row(tr("Select previous / next category"), {QKeySequence(Qt::CTRL | Qt::Key_PageUp), QKeySequence(Qt::CTRL | Qt::Key_PageDown)});
        emoji += row(tr("Insert selected emoji"), {QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)});
        emoji += row(tr("Close picker"), {QKeySequence(Qt::Key_Escape)});
        emoji += row(tr("Move to next / previous field"), {QKeySequence(Qt::Key_Tab), QKeySequence(Qt::SHIFT | Qt::Key_Tab)});
        const QString left = section(tr("Map commands"), canvas) + section(tr("Dragging and resizing"),
            row(tr("Cancel drag or resize"), {QKeySequence(Qt::Key_Escape)}));
        const QString right = section(tr("Selected node"), nodes) + section(tr("Editing a topic"), inlineEdit)
            + section(tr("Node properties"), (config.separateNodePropertiesPanel ? QString() :
                row(tr("Collapse properties panel"), {QKeySequence(Qt::Key_Escape)}))
                + QStringLiteral("<tr><td colspan=2>%1<br>%2<br>%3</td></tr>").arg(
                    tr("When the panel is open and no field has focus:").toHtmlEscaped(),
                    tr("Type the color's row (1-4), then column (1-6).").toHtmlEscaped(),
                    tr("Type 11 to select Auto.").toHtmlEscaped()))
            + section(tr("Emoji picker"), emoji);
        return QStringLiteral("<qt><b>%1</b><p>%2<br>%3</p><table cellspacing=12><tr>"
            "<td valign=top>%4</td><td valign=top>%5</td></tr></table></qt>")
            .arg(tr("Keyboard shortcuts").toHtmlEscaped(),
                 tr("Map shortcuts work when the map has focus.").toHtmlEscaped(),
                 tr("You can type normally in text fields.").toHtmlEscaped(), left, right);
    }
    QAction *action(const char *name, const QString &text, const QList<QKeySequence> &shortcuts, std::function<void()> command) {
        auto *result = new QAction(text, host);
        result->setObjectName(QString::fromLatin1(name));
        canvasBindings.insert(result, shortcuts);
        result->setShortcuts(shortcuts);
        result->setShortcutVisibleInContextMenu(true);
        QStringList keys;
        for (const auto &shortcut : shortcuts) keys.append(shortcut.toString(QKeySequence::NativeText));
        result->setToolTip(keys.isEmpty() ? text : text + QStringLiteral(" (%1)").arg(keys.join(QStringLiteral(", "))));
        result->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        view->addAction(result);
        QObject::connect(result, &QAction::triggered, host, [this, result, command = std::move(command)] {
            const QPointer<MindMapEditor> guard(host);
            if (view->selectionWidgetHasFocus()) return;
            if (!result->isEnabled()) { syncFormatting(); return; }
            if (result == activateNodeAction) {
                QWidget *focus = QApplication::focusWidget();
                if (canActivateNode() && (focus == view || focus == view->viewport()) &&
                    !QApplication::activePopupWidget() && !QApplication::activeModalWidget()) command();
                return; // A host hook may reload or destroy the editor; never accept a draft here.
            }
            if (result->objectName() == QStringLiteral("copy")) {
                if (const auto text = selectedInputText()) {
                    QApplication::clipboard()->setText(*text);
                    return;
                }
            }
            const bool boundTarget = result == boldAction || result == italicAction ||
                result->objectName() == QStringLiteral("resetStyle") ||
                result->objectName() == QStringLiteral("editTags") ||
                result->objectName() == QStringLiteral("editIcons") ||
                result->objectName() == QStringLiteral("editNote") ||
                result->objectName() == QStringLiteral("paste");
            const FormattingBinding binding = formattingBinding();
            const bool committed = view->finishTopicEdit(true);
            if (!guard) return;
            if (!committed || !result->isEnabled() || (boundTarget &&
                !(result == pasteSelection ? validNodeBinding(binding) : validBinding(binding)))) {
                syncFormatting();
                return;
            }
            command();
            if (guard) syncFormatting();
        });
        return result;
    }
    static const NodeChoice *choice(const std::vector<NodeChoice> &nodes, const QString &id) {
        for (const auto &node : nodes) if (node.id == id) return &node;
        return nullptr;
    }
    static void populate(QComboBox *picker, const std::vector<NodeChoice> &nodes, const QSet<QString> &excluded = {}) {
        for (const auto &node : nodes)
            if (!excluded.contains(node.id)) picker->addItem(node.topic + QStringLiteral(" [") + node.id + QLatin1Char(']'), node.id);
    }
    void syncFormatting() {
        const QPointer<MindMapEditor> guard(host);
        const auto node = controller->nodeProperties(controller->selectedNodeId());
        if (!guard) return;
        if (boldAction) {
            const QSignalBlocker blocker(boldAction);
            boldAction->setChecked(node.style.bold.value_or(node.treeRoot));
        }
        if (italicAction) {
            const QSignalBlocker blocker(italicAction);
            italicAction->setChecked(node.style.italic.value_or(view->font().italic()));
        }
        if (fontSizeAction) fontSizeAction->synchronize(node.style.fontSize);
        if (textPalette) textPalette->setColor(node.style.textColor, QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Use the default text color"));
        if (fillPalette) fillPalette->setColor(node.style.backgroundColor, QCoreApplication::translate("m3::qt::NodePropertiesPanel", "Use the default fill"));
        if (toolbarIcons && commaValues(toolbarIcons->text()) != node.icons) {
            const QSignalBlocker blocker(toolbarIcons);
            toolbarIcons->setText(node.icons.join(QStringLiteral(", ")));
        }
        if (popupTags && commaValues(popupTags->text()) != node.tags) {
            const QSignalBlocker blocker(popupTags);
            popupTags->setText(node.tags.join(QStringLiteral(", ")));
        }
    }
    void updateActions() {
        const QPointer<MindMapEditor> guard(host);
        const auto nodes = controller->choices();
        if (!guard) return;
        const auto *node = choice(nodes, controller->selectedNodeId());
        const bool hasLink = controller->selectedLinkId().isEmpty() == false;
        const auto selectedNodes = controller->selectedNodeIds();
        const bool hasNodes = !selectedNodes.isEmpty();
        const auto root = std::find_if(nodes.begin(), nodes.end(), [](const NodeChoice &entry) { return entry.root; });
        const bool deletableNodes = hasNodes && root != nodes.end() && !selectedNodes.contains(root->id);
        const bool writable = host->isEnabled() && !controller->isReadOnly() && !controller->isSourceEditBusy();
        const bool independent = !controller->hasSourceEditHandler();
        const bool editableProperties = writable && !controller->topicOnly();
        const bool movable = writable && node && !node->root;
        undoAction->setEnabled(controller->canUndo());
        redoAction->setEnabled(controller->canRedo());
        addOrphan->setEnabled(writable && independent);
        addChild->setEnabled(writable && node);
        addSibling->setEnabled(writable && node); addSiblingBefore->setEnabled(writable && node);
        for (auto *action : nodeNavigation) action->setEnabled(node);
        updateNodeActivation();
        for (auto *action : nodeEditingActions) {
            const bool panelAvailable = properties || action->objectName() == QStringLiteral("editTopic") ||
                action->objectName() == QStringLiteral("editTags") ||
                action->objectName() == QStringLiteral("editIcons") ||
                action->objectName() == QStringLiteral("editNote");
            const bool editable = action->objectName() == QStringLiteral("editTopic") ? writable : editableProperties;
            action->setEnabled(node && panelAvailable && (editable || action == toggleProperties) &&
                (action != toggleProperties || !config.separateNodePropertiesPanel));
        }
        for (auto *action : toolbarFormattingActions) action->setEnabled(editableProperties && node);
        if (!editableProperties || !node) fontSizeAction->hidePopups();
        if (properties) properties->updateEditability();
        if (!guard) return;
        copySelection->setEnabled(hasNodes || hasLink);
        const auto *mime = QApplication::clipboard()->mimeData();
        pasteSelection->setEnabled(writable && independent && node && mime &&
            (mime->hasFormat(nodeClipboardMimeType) ||
                (editableProperties && host->canInsertFromMimeData(mime, MimeInsertionSource::Clipboard))));
        rootSelection->setEnabled(!nodes.empty());
        clearSelectionAction->setEnabled(hasNodes || hasLink);
        editSelection->setEnabled(writable && (node || (independent && hasLink)));
        editLink->setEnabled(writable && independent && hasLink);
        deleteSelection->setEnabled(writable && independent && (deletableNodes || hasLink));
        move->setEnabled(movable);
        detachNode->setEnabled(movable && independent && !node->parent.isEmpty());
        toggleExpanded->setEnabled(host->isEnabled() && node && !node->children.isEmpty());
        toggleExpanded->setText(node && !node->expanded ? tr("Expand") : tr("Collapse"));
        const auto *parent = node ? choice(nodes, node->parent) : nullptr;
        const auto index = parent ? parent->children.indexOf(node->id) : -1;
        up->setEnabled(writable && parent && index > 0);
        down->setEnabled(writable && parent && index >= 0 && index + 1 < parent->children.size());
        syncFormatting();
    }
    void createNode(TopicOperation operation) {
        if (controller->isReadOnly()) return;
        const QPointer<MindMapEditor> guard(host);
        const QString id = controller->selectedNodeId();
        const auto nodes = controller->choices();
        if (!guard) return;
        const auto *node = choice(nodes, id);
        if (!node) return;
        QString parentId = id;
        QString siblingId;
        int index = -1;
        if ((operation == TopicOperation::SiblingAfter || operation == TopicOperation::SiblingBefore) && !node->parent.isEmpty()) {
            const auto *parent = choice(nodes, node->parent);
            if (!parent) return;
            parentId = parent->id;
            siblingId = id;
            index = int(parent->children.indexOf(id)) + (operation == TopicOperation::SiblingAfter ? 1 : 0);
        }
        const auto *parent = choice(nodes, parentId);
        if (!parent || (!parent->expanded && !controller->setExpanded(parentId, true)) || !guard) return;
        const QString created = controller->addNode(parentId, QString(), index, siblingId);
        if (guard && !created.isEmpty() && controller->selectedNodeId() == created)
            view->beginTopicEdit(created, config.shortcuts.acceptTopic);
    }
    void navigate(Navigation command) {
        const auto nodes = controller->choices();
        if (nodes.empty()) return;
        const auto *node = choice(nodes, controller->selectedNodeId());
        if (!node) return;
        QString target;
        if (command == Navigation::Parent) target = node->parent;
        else if (command == Navigation::Child) {
            if (node->expanded && !node->children.isEmpty()) target = node->children.front();
        } else {
            const auto *parent = choice(nodes, node->parent);
            if (!parent) return;
            const auto index = parent->children.indexOf(node->id) + (command == Navigation::PreviousSibling ? -1 : 1);
            if (index >= 0 && index < parent->children.size()) target = parent->children[index];
        }
        if (!target.isEmpty()) controller->selectNode(target);
    }
    void editLinkDialog() {
        if (controller->isReadOnly()) return;
        const auto nodes = controller->choices();
        if (nodes.empty()) return;
        const QString id = controller->selectedLinkId();
        const auto link = controller->linkChoice(id);
        if (link.id.isEmpty()) return;
        const QPointer<MindMapEditor> guard(host);
        QPointer<QDialog> dialog(new QDialog(host));
        mutationDialog = dialog;
        dialog->setWindowTitle(tr("Edit link"));
        auto *form = new QFormLayout(dialog);
        auto *source = new QComboBox(dialog), *target = new QComboBox(dialog);
        source->setObjectName(QStringLiteral("sourceNode")); target->setObjectName(QStringLiteral("targetNode"));
        populate(source, nodes); populate(target, nodes);
        source->setCurrentIndex(source->findData(link.source));
        target->setCurrentIndex(target->findData(link.target));
        auto *topic = new QLineEdit(link.topic, dialog);
        topic->setObjectName(QStringLiteral("linkTopic"));
        auto *directed = new QCheckBox(tr("Directed"), dialog);
        directed->setObjectName(QStringLiteral("directed")); directed->setChecked(link.direction != LinkDirection::None);
        form->addRow(tr("Source"), source); form->addRow(tr("Target"), target);
        form->addRow(tr("Topic"), topic); form->addRow(directed);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
        form->addRow(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, dialog.data(), &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, dialog.data(), &QDialog::reject);
        const bool accepted = dialog->exec() == QDialog::Accepted;
        if (!guard || !dialog) return;
        if (!accepted) { delete dialog.data(); return; }
        const QString sourceId = source->currentData().toString(), targetId = target->currentData().toString();
        const QString linkTopic = topic->text();
        const bool isDirected = directed->isChecked();
        delete dialog.data();
        if (!guard) return;
        controller->updateLink(id, sourceId, targetId, isDirected, linkTopic);
    }
    void moveDialog() {
        if (controller->isReadOnly()) return;
        const auto nodes = controller->choices();
        const QString id = controller->selectedNodeId();
        const auto *node = choice(nodes, id);
        if (!node || node->root) return;
        QSet<QString> excluded{id};
        // Choices arrive in child preorder: each excluded parent precedes its descendants.
        for (const auto &entry : nodes) if (excluded.contains(entry.parent)) excluded.insert(entry.id);
        const QPointer<MindMapEditor> guard(host);
        QPointer<QDialog> dialog(new QDialog(host));
        mutationDialog = dialog;
        dialog->setWindowTitle(tr("Move node"));
        auto *form = new QFormLayout(dialog);
        auto *parent = new QComboBox(dialog);
        parent->setObjectName(QStringLiteral("newParent"));
        populate(parent, nodes, excluded);
        auto *index = new QSpinBox(dialog);
        index->setObjectName(QStringLiteral("insertIndex"));
        auto range = [&] {
            const auto *destination = choice(nodes, parent->currentData().toString());
            const int maximum = destination ? int(destination->children.size()) - (destination->id == node->parent ? 1 : 0) : 0;
            index->setRange(0, maximum);
            index->setValue(maximum);
        };
        QObject::connect(parent, QOverload<int>::of(&QComboBox::currentIndexChanged), dialog.data(), range);
        if (!node->parent.isEmpty()) parent->setCurrentIndex(parent->findData(node->parent));
        range();
        const auto *oldParent = choice(nodes, node->parent);
        if (oldParent) index->setValue(int(oldParent->children.indexOf(id)));
        form->addRow(tr("New parent"), parent); form->addRow(tr("Insertion index (zero-based)"), index);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
        form->addRow(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, dialog.data(), &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, dialog.data(), &QDialog::reject);
        const bool accepted = dialog->exec() == QDialog::Accepted;
        if (!guard || !dialog) return;
        const QString parentId = parent->currentData().toString();
        const int insertionIndex = index->value();
        delete dialog.data();
        if (guard && accepted) controller->moveNode(id, parentId, insertionIndex);
    }
    void reorder(int delta) {
        const auto nodes = controller->choices();
        const auto *node = choice(nodes, controller->selectedNodeId());
        const auto *parent = node ? choice(nodes, node->parent) : nullptr;
        if (parent) controller->moveNode(node->id, parent->id, int(parent->children.indexOf(node->id)) + delta);
    }
    Private(MindMapEditor *editor, const EditorConfig &settings) : QObject(editor), host(editor), config(settings) {
        auto *layout = new QVBoxLayout(editor);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        view = new MindMapView(editor, config.showTreeEdges);
        canvasViewport = view->viewport();
        QObject::connect(view, &MindMapView::topicEditingChanged, this, [this](bool editing) {
            topicEditing = editing;
            updateCanvasBindings();
        });
        view->setStyle(config.style);
        error = new QLabel(editor);
        error->setTextFormat(Qt::PlainText); error->setWordWrap(true); error->hide();
        controller = new MindMapController(*view, config, editor);
        view->setTopicCommitHandler([model = QPointer<MindMapController>(controller)](
            const QString &id, const QString &draft, const QString &previousDraft, bool link) {
            return model && (link ? model->commitLinkTopicEdit(id, draft) : model->commitTopicEdit(id, draft, previousDraft));
        });
        undoAction = action("undo", tr("Undo"), config.shortcuts.undo, [this] { host->undo(); });
        redoAction = action("redo", tr("Redo"), config.shortcuts.redo, [this] { host->redo(); });
        addOrphan = action("addOrphan", tr("Add Orphan Node"), {}, [this] {
            const QPointer<MindMapEditor> guard(host);
            const QString created = controller->addNode({}, {}, -1);
            if (guard && !created.isEmpty() && controller->selectedNodeId() == created)
                view->beginTopicEdit(created, config.shortcuts.acceptTopic);
        });
        addChild = action("addChild", tr("Add Child"), config.shortcuts.addChild, [this] { createNode(TopicOperation::Child); });
        addSibling = action("addSibling", tr("Add Sibling"), config.shortcuts.addSibling, [this] { createNode(TopicOperation::SiblingAfter); });
        addSiblingBefore = action("addSiblingBefore", tr("Add Sibling Before"), config.shortcuts.addSiblingBefore, [this] { createNode(TopicOperation::SiblingBefore); });
        editSelection = action("editSelection", tr("Rename/Edit"), config.shortcuts.editSelection, [this] {
            if (controller->selectedLinkId().isEmpty())
                view->beginTopicEdit(controller->selectedNodeId(), config.shortcuts.acceptTopic);
            else view->beginLinkTopicEdit(controller->selectedLinkId(), config.shortcuts.acceptTopic);
        });
        activateNodeAction = action("activateNode", tr("Activate node"), config.shortcuts.activateNode, [this] {
            const QString id = controller->selectedNodeId();
            host->onNodeActivated(id);
        });
        deleteSelection = action("deleteSelection", tr("Delete"), config.shortcuts.deleteSelection, [this] {
            const auto link = controller->selectedLinkId();
            if (!link.isEmpty()) { controller->removeLink(link); return; }
            const auto nodes = controller->selectedNodeIds();
            if (nodes.isEmpty()) return;
            const QPointer<MindMapEditor> guard(host);
            if (config.confirmSubtreeDeletion && QMessageBox::question(host,
                nodes.size() == 1 ? tr("Delete subtree") : tr("Delete subtrees"),
                nodes.size() == 1 ? tr("Delete this node and all its descendants?")
                    : tr("Delete the %1 selected nodes and all their descendants?").arg(nodes.size()),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
            if (guard && controller->selectedNodeIds() == nodes) controller->removeSelectedNodes();
        });
        toggleExpanded = action("toggleExpanded", tr("Expand/Collapse"), config.shortcuts.toggleExpanded, [this] {
            const auto nodes = controller->choices();
            const auto *node = choice(nodes, controller->selectedNodeId());
            if (node) controller->setExpanded(node->id, !node->expanded);
        });
        move = action("moveNode", tr("Move..."), config.shortcuts.moveNode, [this] { moveDialog(); });
        detachNode = action("detachNode", tr("Detach Subtree"), {}, [this] {
            controller->moveNode(controller->selectedNodeId(), {}, -1);
        });
        up = action("moveUp", tr("Move Up"), config.shortcuts.moveUp, [this] { reorder(-1); });
        down = action("moveDown", tr("Move Down"), config.shortcuts.moveDown, [this] { reorder(1); });
        editLink = action("editLink", tr("Link properties..."), {}, [this] { editLinkDialog(); });
        auto *zoomIn = action("zoomIn", tr("Zoom In"), config.shortcuts.zoomIn, [this] { view->zoom(1.2); });
        auto *zoomOut = action("zoomOut", tr("Zoom Out"), config.shortcuts.zoomOut, [this] { view->zoom(1 / 1.2); });
        auto *resetZoom = action("resetZoom", tr("100%"), config.shortcuts.resetZoom, [this] { view->resetZoom(); });
        auto *fit = action("fit", tr("Fit Page"), config.shortcuts.fit, [this] { view->fitContents(); });
        auto *fitWidth = action("fitWidth", tr("Fit Width"), config.shortcuts.fitWidth, [this] { view->fitWidth(); });
        rootSelection = action("selectRoot", tr("Focus Main Node"), config.shortcuts.selectRoot, [this] { host->focusRoot(); });
        nodeNavigation = {
            action("selectParent", tr("Select parent"), config.shortcuts.selectParent, [this] { navigate(Navigation::Parent); }),
            action("selectChild", tr("Select first child"), config.shortcuts.selectChild, [this] { navigate(Navigation::Child); }),
            action("previousSibling", tr("Select previous sibling"), config.shortcuts.previousSibling, [this] { navigate(Navigation::PreviousSibling); }),
            action("nextSibling", tr("Select next sibling"), config.shortcuts.nextSibling, [this] { navigate(Navigation::NextSibling); })
        };
        copySelection = action("copy", tr("Copy"), {QKeySequence(QKeySequence::Copy)}, [this] {
            const QPointer<MindMapEditor> guard(host);
            const QString text = host->selectedText();
            if (!guard) return;
            if (controller->selectedNodeIds().isEmpty()) {
                QApplication::clipboard()->setText(text);
                return;
            }
            const QByteArray nodes = controller->copySelectedNodes();
            if (!guard || nodes.isEmpty()) return;
            auto mime = std::make_unique<QMimeData>();
            mime->setText(text);
            mime->setData(nodeClipboardMimeType, nodes);
            QApplication::clipboard()->setMimeData(mime.release());
        });
        pasteSelection = action("paste", tr("Paste"), {QKeySequence(QKeySequence::Paste)}, [this] {
            const QString target = controller->selectedNodeId();
            const QMimeData *source = QApplication::clipboard()->mimeData();
            if (!canEditNode() || !source) return;
            if (source->hasFormat(nodeClipboardMimeType)) {
                const QPointer<MindMapEditor> guard(host);
                const FormattingBinding binding = formattingBinding();
                const QByteArray nodes = source->data(nodeClipboardMimeType);
                if (guard && validNodeBinding(binding)) controller->pasteNodes(target, nodes);
            } else if (canFormat() && host->canInsertFromMimeData(source, MimeInsertionSource::Clipboard)) {
                host->insertFromMimeData(target, source, MimeInsertionSource::Clipboard);
            }
        });
        clearSelectionAction = action("clearSelection", tr("Clear selection"), config.shortcuts.clearSelection, [this] { controller->clearSelection(); });
        layout->addWidget(view, 1); layout->addWidget(error);
        properties = new NodePropertiesPanel(editor, view, controller, config.separateNodePropertiesPanel);
        nodeEditingActions = {
            boldAction = action("toggleBold", tr("Toggle bold"), config.shortcuts.toggleBold, [this] { if (properties) properties->activate(NodePropertiesPanel::Action::ToggleBold); }),
            italicAction = action("toggleItalic", tr("Toggle italic"), config.shortcuts.toggleItalic, [this] { if (properties) properties->activate(NodePropertiesPanel::Action::ToggleItalic); }),
            action("resetStyle", tr("Reset style"), config.shortcuts.resetStyle, [this] { if (properties) properties->activate(NodePropertiesPanel::Action::ResetStyle); }),
            action("textColor", tr("Text color"), config.shortcuts.textColor, [this] { if (properties) properties->activate(NodePropertiesPanel::Action::TextColor); }),
            action("fillColor", tr("Fill color"), config.shortcuts.fillColor, [this] { if (properties) properties->activate(NodePropertiesPanel::Action::FillColor); }),
            action("editTags", tr("Edit tags"), config.shortcuts.editTags, [this] { editNodeField(NodeField::Tags, formattingBinding()); }),
            action("editIcons", tr("Edit icons"), config.shortcuts.editIcons, [this] { editNodeField(NodeField::Icons, formattingBinding()); }),
            action("editNote", tr("Edit Note"), config.shortcuts.editNote, [this] { editNodeField(NodeField::Note, formattingBinding()); }),
            toggleProperties = action("toggleProperties", tr("Toggle properties panel"),
                config.separateNodePropertiesPanel ? QList<QKeySequence>{} : config.shortcuts.toggleProperties,
                [this] { if (properties) properties->activate(NodePropertiesPanel::Action::ToggleProperties); }),
            action("editTopic", tr("Edit topic"), config.shortcuts.editTopic, [this] {
                const QString id = controller->selectedNodeId();
                if (!id.isEmpty()) view->beginTopicEdit(id, config.shortcuts.acceptTopic);
            })
        };
        boldAction->setCheckable(true);
        italicAction->setCheckable(true);
        fontSizeAction = new FontSizeAction(editor, [this](qreal size) { applyFontSize(size); });
        toolbarFormattingActions.append(fontSizeAction);
        createColorPopup(textPopup, "textColorPopup", "Text color", QStringLiteral("toolbarText_"),
                         QStringLiteral("color"), textPalette);
        createColorPopup(fillPopup, "fillColorPopup", "Fill color", QStringLiteral("toolbarFill_"),
                         QStringLiteral("background"), fillPalette);
        createIconsPopup();
        createTagsPopup();
        for (auto *action : nodeEditingActions) action->setAutoRepeat(false);
        auto *helpAction = action("showHelp", tr("Shortcuts Help"), config.shortcuts.showHelp, [this] { showHelp(); });
        helpAction->setAutoRepeat(false);
        // Snapshot configured bindings before inline editing temporarily clears them.
        shortcutHelpText = shortcutHelp();
        view->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(view, &QWidget::customContextMenuRequested, editor, [this, zoomIn, zoomOut, resetZoom, fit, fitWidth, helpAction](const QPoint &point) {
            const QPointer<MindMapEditor> guard(host);
            const auto nodeLink = view->nodeLinkAt(point);
            const QString imageNodeId = view->nodeImageAt(point);
            const quint64 linkEpoch = formattingEpoch;
            if (!view->finishTopicEdit(true) || !guard) return;
            if (!nodeLink.url.isEmpty()) {
                if (linkEpoch != formattingEpoch || !host->isEnabled()) return;
                QPointer<QMenu> menu = new QMenu(host);
                menu->addAction(tr("Open Link"), host, [this, nodeLink, linkEpoch] {
                    if (linkEpoch != formattingEpoch || !host->isEnabled()) return;
                    // The host may destroy this action and editor during activation.
                    const QString nodeId = nodeLink.nodeId;
                    const QString url = controller->resolveResourceUrl(nodeLink.url);
                    emit host->nodeLinkActivated(nodeId, url, true);
                });
                menu->addAction(tr("Copy Link"), host, [this, linkUrl = nodeLink.url, linkEpoch] {
                    if (linkEpoch == formattingEpoch && host->isEnabled())
                        QApplication::clipboard()->setText(linkUrl);
                });
                menu->exec(view->viewport()->mapToGlobal(point));
                if (menu) delete menu.data();
                return;
            }
            if (!imageNodeId.isEmpty()) {
                if (linkEpoch != formattingEpoch || !host->isEnabled()) return;
                // Parent ownership may destroy the menu inside a host callback or exec.
                QPointer<QMenu> imageMenu = new QMenu(host);
                emit host->nodeImageContextMenuRequested(imageNodeId, imageMenu.data());
                if (!guard || !imageMenu) return;
                if (linkEpoch != formattingEpoch || !host->isEnabled()) {
                    delete imageMenu.data();
                    return;
                }
                if (!imageMenu->isEmpty()) {
                    imageMenu->exec(view->viewport()->mapToGlobal(point));
                    if (imageMenu) delete imageMenu.data();
                    return;
                }
                delete imageMenu.data();
                if (!guard) return;
            }
            const QString nodeId = controller->selectedNodeId();
            const bool hasNode = nodeId.isEmpty() == false;
            const QString linkId = controller->selectedLinkId();
            const FormattingBinding binding = formattingBinding();
            const QPoint globalPoint = view->mapToGlobal(point);
            std::optional<NodeField> field;
            {
                // Parent ownership may destroy the menu inside a host callback or exec.
                QPointer<QMenu> menu = new QMenu(host);
                if (controller->selectedNodeIds().size() > 1) {
                    menu->addAction(deleteSelection);
                } else if (hasNode) {
                    const auto node = controller->nodeProperties(nodeId);
                    if (!guard || !menu || node.id.isEmpty()) {
                        if (menu) delete menu.data();
                        return;
                    }
                    menu->addActions({addChild, addSibling, addSiblingBefore});
                    menu->addAction(tr("Duplicate"), host, [this, binding] {
                        if (validNodeBinding(binding)) controller->duplicateNode(binding.node);
                    })->setEnabled(canEditNode() && !controller->hasSourceEditHandler());
                    menu->addSeparator();
                    menu->addActions({copySelection, pasteSelection});
                    menu->addSeparator();
                    menu->addAction(editSelection);
                    const auto addField = [&](const QString &label, NodeField target) {
                        auto *action = menu->addAction(label);
                        action->setEnabled(canFormat());
                        QObject::connect(action, &QAction::triggered, menu.data(), [&field, target] { field = target; });
                    };
                    addField(tr("Add Tags"), NodeField::Tags);
                    addField(tr("Add Icons"), NodeField::Icons);
                    addField(tr("Add URL"), NodeField::Url);
                    addField(tr("Add Image"), NodeField::Image);
                    addField(tr("Add Note"), NodeField::Note);
                    auto *branchMenu = menu->addMenu(tr("Branch Color"));
                    branchMenu->setEnabled(canFormat());
                    auto *branchGroup = new QActionGroup(branchMenu);
                    branchGroup->setExclusive(true);
                    auto addBranchColor = [&](const QString &label, const QColor &color, const QJsonValue &value) {
                        auto *action = branchMenu->addAction(label);
                        action->setCheckable(true);
                        branchGroup->addAction(action);
                        action->setChecked(color == node.style.branchColor);
                        if (color.isValid()) {
                            QPixmap swatch(16, 16);
                            swatch.fill(color);
                            QPainter painter(&swatch);
                            painter.setPen(branchMenu->palette().color(QPalette::Mid));
                            painter.drawRect(0, 0, 15, 15);
                            painter.end();
                            action->setIcon(QIcon(swatch));
                        }
                        QObject::connect(action, &QAction::triggered, host, [this, nodeId, value] {
                            const QJsonObject patch{{QStringLiteral("style"),
                                QJsonObject{{QStringLiteral("branchColor"), value}}}};
                            controller->updateNodeProperties(nodeId, QJsonDocument(patch).toJson(QJsonDocument::Compact));
                        });
                    };
                    addBranchColor(tr("Auto"), QColor(), QJsonValue(QJsonValue::Null));
                    for (const auto &entry : nodeColors) {
                        const QString hex = QString::fromLatin1(entry.hex);
                        addBranchColor(tr("%1 (%2)").arg(QCoreApplication::translate("m3::qt::NodeColors", entry.name), hex), QColor(hex), hex);
                    }
                    menu->addSeparator();
                    menu->addAction(tr("Expand All"), host, [this, nodeId] {
                        controller->setExpanded(nodeId, true, true);
                    })->setEnabled(toggleExpanded->isEnabled());
                    menu->addAction(tr("Collapse All"), host, [this, nodeId] {
                        controller->setExpanded(nodeId, false, true);
                    })->setEnabled(toggleExpanded->isEnabled());
                    menu->addSeparator();
                    menu->addActions({move, detachNode, deleteSelection, up, down});
                    emit host->nodeContextMenuRequested(nodeId, menu.data());
                    if (!guard || !menu) return;
                    if (linkEpoch != formattingEpoch || !host->isEnabled()) {
                        delete menu.data();
                        return;
                    }
                } else if (!linkId.isEmpty()) {
                    const auto link = controller->linkChoice(linkId);
                    if (!guard || !menu || link.id.isEmpty()) {
                        if (menu) delete menu.data();
                        return;
                    }
                    menu->addAction(editSelection);
                    menu->addSeparator();
                    auto *group = new QActionGroup(menu.data());
                    group->setExclusive(true);
                    const struct { const char *text; LinkDirection direction; } choices[] = {
                        {"---", LinkDirection::None}, {"<---", LinkDirection::Backward},
                        {"--->", LinkDirection::Forward}, {"<--->", LinkDirection::Both}
                    };
                    for (const auto &choice : choices) {
                        auto *action = menu->addAction(QString::fromLatin1(choice.text));
                        action->setEnabled(!controller->isReadOnly() && !controller->hasSourceEditHandler() && !controller->isSourceEditBusy());
                        action->setCheckable(true);
                        group->addAction(action);
                        action->setChecked(link.direction == choice.direction);
                        QObject::connect(action, &QAction::triggered, host, [this, linkId, direction = choice.direction] {
                            controller->setLinkDirection(linkId, direction);
                        });
                    }
                    menu->addSeparator();
                    menu->addAction(deleteSelection);
                } else {
                    menu->addActions({rootSelection, fitWidth, fit, resetZoom, zoomIn, zoomOut});
                    menu->addSeparator();
                    menu->addAction(addOrphan);
                    menu->addSeparator();
                    menu->addAction(helpAction);
                    emit host->backgroundContextMenuRequested(menu.data());
                    if (!guard || !menu) return;
                }
                if (!linkId.isEmpty() || controller->selectedNodeIds().size() > 1) {
                    menu->addSeparator();
                    menu->addAction(copySelection);
                }
                menu->exec(globalPoint);
                if (menu) delete menu.data();
            }
            // Host field editors may destroy this editor; the menu must be gone first.
            if (guard && field) editNodeField(*field, binding, globalPoint);
        });
        QObject::connect(controller, &MindMapController::documentChanged, editor, [this, editor] {
            const QPointer<MindMapEditor> guard(editor);
            scheduleSelectionWidget();
            updateActions();
            if (guard) emit editor->documentChanged();
        });
        QObject::connect(controller, &MindMapController::undoAvailable, undoAction, &QAction::setEnabled);
        QObject::connect(controller, &MindMapController::redoAvailable, redoAction, &QAction::setEnabled);
        QObject::connect(controller, &MindMapController::undoAvailable, editor, &MindMapEditor::undoAvailable);
        QObject::connect(controller, &MindMapController::redoAvailable, editor, &MindMapEditor::redoAvailable);
        QObject::connect(controller, &MindMapController::selectionChanged, editor, [this, editor](const QString &node, const QString &link) {
            const QPointer<MindMapEditor> guard(editor);
            ++widgetGeneration;
            scheduleSelectionWidget();
            invalidateFormatting();
            if (!guard) return;
            updateActions();
            if (guard) emit editor->selectionChanged(node, link);
        });
        QObject::connect(controller, &MindMapController::errorOccurred, editor, [this, editor](const QString &message) {
            error->setText(message); error->show(); emit editor->errorOccurred(message);
        });
        QObject::connect(controller, &MindMapController::commandSucceeded, editor, [this] { error->clear(); error->hide(); updateActions(); });
        QObject::connect(controller, &MindMapController::imageRequested, editor, &MindMapEditor::imageRequested);
        QObject::connect(controller, &MindMapController::layoutDirectionChanged, editor, &MindMapEditor::layoutDirectionChanged);
        QObject::connect(view, &MindMapView::zoomChanged, editor, &MindMapEditor::zoomChanged);
        QObject::connect(view, &MindMapView::pendingEditChanged, editor, &MindMapEditor::pendingEditChanged);
        QObject::connect(QApplication::clipboard(), &QClipboard::dataChanged, editor, [this] { updateActions(); });
        QObject::connect(view, &MindMapView::nodePicked, controller, &MindMapController::selectNode);
        QObject::connect(view, &MindMapView::nodeSelectionToggled, controller, &MindMapController::toggleNodeSelection);
        QObject::connect(view, &MindMapView::nodeClicked, editor, [this](const QString &id, bool dispatchHook) {
            const QPointer<MindMapEditor> guard(host);
            const quint64 revision = controller->revision();
            const quint64 generation = view->interactionGeneration();
            emit host->nodeClicked(id);
            if (guard && dispatchHook && controller->revision() == revision &&
                view->interactionGeneration() == generation && canActivateNode() &&
                controller->selectedNodeId() == id) host->onNodeClicked(id);
        });
        QObject::connect(view, &MindMapView::nodeDoubleClicked, editor, [this](const QString &id) {
            if (canActivateNode() && controller->selectedNodeId() == id) host->onNodeDoubleClicked(id);
        });
        QObject::connect(view, &MindMapView::noteEditRequested, editor, [this](const QString &id) {
            if (canFormat() && controller->selectedNodeId() == id) host->onEditNote(id);
        });
        QObject::connect(view, &MindMapView::nodeLinkActivated, editor, [this, editor](const QString &id, const QString &url) {
            const QString resolved = controller->resolveResourceUrl(url);
            emit editor->nodeLinkActivated(id, resolved, false);
        });
        QObject::connect(view, &MindMapView::nodeImageActivated, editor, [editor](const QString &id, const QImage &image) {
            if (editor->isEnabled()) emit editor->nodeImageActivated(id, image);
        });
        view->setMimeDataPredicate([editor](const QMimeData *source) {
            return !editor->isBasicMode() && editor->canInsertFromMimeData(source, MimeInsertionSource::Drop);
        });
        QObject::connect(view, &MindMapView::mimeDataDropped, editor, [this, editor](const QString &nodeId, const QMimeData *source) {
            if (!editor->isEnabled() || controller->isReadOnly() || controller->topicOnly() || nodeId.isEmpty() ||
                controller->selectedNodeIds().size() > 1 ||
                !editor->canInsertFromMimeData(source, MimeInsertionSource::Drop)) return;
            // Do not commit an unrelated inline draft: the host owns drop policy.
            editor->insertFromMimeData(nodeId, source, MimeInsertionSource::Drop);
        });
        QObject::connect(view, &MindMapView::imageResizeRequested, controller,
            [this](const QString &id, const QString &url, const QSizeF &original, const QSizeF &size) {
                const auto node = controller->nodeProperties(id);
                if (controller->selectedNodeId() != id || !node.image || node.image->url != url ||
                    QSizeF(node.image->width, node.image->height) != original) return;
                const QJsonObject image{{QStringLiteral("url"), url},
                    {QStringLiteral("width"), size.width()}, {QStringLiteral("height"), size.height()}};
                controller->updateNodeProperties(id,
                    QJsonDocument(QJsonObject{{QStringLiteral("image"), image}}).toJson(QJsonDocument::Compact));
            });
        QObject::connect(view, &MindMapView::cameraReady, editor, &MindMapEditor::cameraReady);
        QObject::connect(view, &MindMapView::nodeMoveRequested, controller, &MindMapController::moveNode);
        QObject::connect(view, &MindMapView::linkPicked, controller, &MindMapController::selectLink);
        QObject::connect(view, &MindMapView::emptyPicked, controller, &MindMapController::clearSelection);
        QObject::connect(view, &MindMapView::expansionRequested, controller,
            [model = controller](const QString &id, bool expanded) { model->setExpanded(id, expanded); });
        QObject::connect(view, &MindMapView::appearanceChanged, editor, [this] {
            const QPointer<MindMapEditor> guard(host);
            view->measureSelectionWidget(true);
            if (!guard) return;
            controller->refreshAppearance();
        });
        QObject::connect(view, &MindMapView::appearanceChanged, editor, [this] { syncFormatting(); });
        QObject::connect(view, &MindMapView::selectionWidgetInvalidated, this, [this] {
            if (shuttingDown) return;
            ++widgetGeneration;
            // Reselection may coalesce into one queued turn. A retired live input
            // is not a cached null result, even for the same typed ID.
            widgetAttempt = {};
            scheduleSelectionWidget();
        });
        QObject::connect(qApp, &QApplication::focusChanged, this, [this] { updateCanvasBindings(); });
        QObject::connect(view, &MindMapView::nativeGestureFinished, this, [this] {
            if (widgetWaitingForGesture) scheduleSelectionWidget();
        });
        QObject::connect(view, &MindMapView::editRequested, editSelection, &QAction::trigger);
        QObject::connect(view, &MindMapView::linkEndpointChangeRequested, controller, &MindMapController::reconnectLink);
        QObject::connect(view, &MindMapView::linkCreationRequested, editor, [this](const QString &source, const QString &target) {
            const QPointer<MindMapEditor> guard(host);
            const QString created = controller->addLink(source, target, false, {});
            if (guard && !created.isEmpty() && controller->selectedLinkId() == created)
                view->beginLinkTopicEdit(created, config.shortcuts.acceptTopic);
        });
        qApp->installEventFilter(this);
        controller->newDocument(QStringLiteral("Central topic"));
        updateActions();
        scheduleSelectionWidget();
    }
};
MindMapEditor::MindMapEditor(QWidget *parent) : MindMapEditor(EditorConfig{}, parent) {}
MindMapEditor::MindMapEditor(const EditorConfig &config, QWidget *parent)
    : QWidget(parent) {
    initializeM3Resources();
    d = std::make_unique<Private>(this, config);
    setFocusProxy(d->view);
}
MindMapEditor::~MindMapEditor() {
    d->shuttingDown = true;
    qApp->removeEventFilter(d.get());
    d->view->retireSelectionWidget();
    d->invalidateFormatting();
    // The host may have borrowed visual parenting; panel callbacks still use our model/view.
    delete d->properties.data();
    // Disarm the input before QWidget teardown can send it a committing FocusOut.
    delete d->view;
}
QAction *MindMapEditor::commandAction(const QString &name) const {
    return name.isEmpty() ? nullptr : findChild<QAction *>(name, Qt::FindDirectChildrenOnly);
}
QWidget *MindMapEditor::nodeWidget() const {
    return !d->shuttingDown && d->widgetAttempt.kind == SelectionWidgetKind::Node &&
        d->widgetAttemptDocument == d->controller->documentGeneration() &&
        d->widgetAttempt == d->selectedWidgetKey() ? d->view->selectionWidget() : nullptr;
}
QWidget *MindMapEditor::linkWidget() const {
    return !d->shuttingDown && d->widgetAttempt.kind == SelectionWidgetKind::Link &&
        d->widgetAttemptDocument == d->controller->documentGeneration() &&
        d->widgetAttempt == d->selectedWidgetKey() ? d->view->selectionWidget() : nullptr;
}
void MindMapEditor::refreshNodeWidget() { d->requestSelectionWidgetRefresh(SelectionWidgetKind::Node); }
void MindMapEditor::refreshLinkWidget() { d->requestSelectionWidgetRefresh(SelectionWidgetKind::Link); }
QWidget *MindMapEditor::nodePropertiesPanel() const {
    if (!d->config.separateNodePropertiesPanel || !d->properties) return nullptr;
    d->properties->ensureNoteEditor();
    return d->properties.data();
}
void MindMapEditor::setSeparateNodePropertiesPanel(bool separate) {
    if (isSourceEditBusy()) return;
    d->requestedSeparateProperties = separate;
    if (d->changingPropertiesPlacement || d->config.separateNodePropertiesPanel == separate) return;
    const QPointer<MindMapEditor> guard(this);
    const QPointer<QWidget> focused = QApplication::focusWidget();
    const bool restorePanelFocus = focused && d->properties && d->properties->isAncestorOf(focused);
    d->changingPropertiesPlacement = true;
    while (d->config.separateNodePropertiesPanel != d->requestedSeparateProperties) {
        const bool target = d->requestedSeparateProperties;
        emit nodePropertiesPanelAboutToChange();
        if (!guard) return;
        d->config.separateNodePropertiesPanel = target;
        if (d->properties) d->properties->setSeparated(target);
        if (!guard) return;
        d->toggleProperties->setShortcuts(target || d->topicEditing || d->view->selectionWidgetHasFocus()
            ? QList<QKeySequence>{} : d->config.shortcuts.toggleProperties);
        if (!guard) return;
        QStringList keys;
        if (!target) for (const auto &key : d->config.shortcuts.toggleProperties)
            keys.append(key.toString(QKeySequence::NativeText));
        d->toggleProperties->setToolTip(keys.isEmpty() ? d->toggleProperties->text()
            : d->toggleProperties->text() + QStringLiteral(" (%1)").arg(keys.join(QStringLiteral(", "))));
        if (!guard) return;
        // Only placement changes; do not refresh the model, fields, or formatting popups.
        d->toggleProperties->setEnabled(d->properties && !target && isEnabled() && !d->controller->selectedNodeId().isEmpty());
        if (!guard) return;
        d->shortcutHelpDirty = true;
        d->updateShortcutHelp();
        if (!guard) return;
        emit nodePropertiesPanelChanged();
        if (!guard) return;
    }
    d->changingPropertiesPlacement = false;
    if (restorePanelFocus && focused && focused->isVisible() && focused->isEnabled())
        focused->setFocus(Qt::OtherFocusReason);
}
void MindMapEditor::collapseNodeProperties() { if (d->properties) d->properties->collapse(); }
void MindMapEditor::setNodeUrlAction(QAction *action) { if (d->properties) d->properties->setUrlAction(action); }
void MindMapEditor::setStyle(const EditorConfig::Style &style) {
    if (isSourceEditBusy()) return;
    d->config.style = style;
    d->view->setStyle(style);
}
void MindMapEditor::setIncidentLinkHighlighting(const IncidentLinkHighlighting &policy) {
    d->view->setIncidentLinkHighlighting(policy);
}
void MindMapEditor::setSectionNumbering(bool enabled, const QString &pattern) {
    if (isSourceEditBusy()) return;
    d->config.autoSectionNumbering = enabled;
    d->config.sectionNumberPattern = pattern;
    d->controller->setSectionNumbering(enabled, pattern);
}
void MindMapEditor::setUndoLimit(int limit) {
    if (isSourceEditBusy()) return;
    d->config.undoLimit = qMax(0, limit);
    d->controller->setUndoLimit(d->config.undoLimit);
}
void MindMapEditor::setConfirmSubtreeDeletion(bool enabled) { d->config.confirmSubtreeDeletion = enabled; }
QStringList MindMapEditor::automaticBranchColors() {
    static const QStringList colors = [] {
        QStringList result;
        result.reserve(std::size(nodeColors));
        for (const auto &entry : nodeColors)
            if (entry.automaticBranch) result.append(QString::fromLatin1(entry.hex));
        return result;
    }();
    return colors;
}
void MindMapEditor::setAutoRandomBranchColor(bool enabled) {
    if (isSourceEditBusy()) return;
    d->config.autoRandomBranchColor = enabled;
    d->controller->setAutoRandomBranchColor(enabled);
}
bool MindMapEditor::canInsertFromMimeData(const QMimeData *source, MimeInsertionSource origin) const {
    return origin == MimeInsertionSource::Drop && !droppedLocalFilePath(source).isEmpty();
}
void MindMapEditor::insertFromMimeData(const QString &nodeId, const QMimeData *source, MimeInsertionSource origin) {
    if (origin != MimeInsertionSource::Drop || !isEnabled() || isReadOnly() || isBasicMode() || hasSourceEditHandler()) return;
    const QString path = droppedLocalFilePath(source);
    if (path.isEmpty()) return;
    const QJsonObject patch{{QStringLiteral("hyperLink"), QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded)}};
    updateNode(nodeId, QJsonDocument(patch).toJson(QJsonDocument::Compact));
}
QPlainTextEdit *MindMapEditor::createNoteEditor(QWidget *parent) { return new QPlainTextEdit(parent); }
QWidget *MindMapEditor::createNodeWidget(const QString &) { return nullptr; }
QWidget *MindMapEditor::createLinkWidget(const QString &) { return nullptr; }
void MindMapEditor::onNodeClicked(const QString &) {}
void MindMapEditor::onNodeDoubleClicked(const QString &nodeId) {
    if (d->canActivateNode() && !isReadOnly() && d->controller->selectedNodeId() == nodeId)
        d->editSelection->trigger();
}
void MindMapEditor::onNodeActivated(const QString &) {}
void MindMapEditor::onEditNote(const QString &nodeId) {
    if (!d->canFormat() || d->controller->selectedNodeId() != nodeId || !d->properties) return;
    const QPointer<MindMapEditor> guard(this);
    const auto node = d->controller->nodeProperties(nodeId);
    if (guard && node.id == nodeId && d->canFormat() && d->controller->selectedNodeId() == nodeId && d->properties)
        d->properties->activate(NodePropertiesPanel::Action::Note);
}
void MindMapEditor::onAddUrl(const QString &) {}
void MindMapEditor::onAddImage(const QString &) {}
bool MindMapEditor::newDocument(const QString &topic) {
    if (isSourceEditBusy()) return false;
    const QPointer<MindMapEditor> guard(this);
    d->invalidateFormatting();
    return guard && d->controller->newDocument(topic);
}
bool MindMapEditor::loadJson(const QByteArray &json) {
    if (isSourceEditBusy()) return false;
    if (std::all_of(json.cbegin(), json.cend(), [](char ch) {
            return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
        })) return newDocument();

    const QPointer<MindMapEditor> guard(this);
    d->invalidateFormatting();
    return guard && d->controller->loadJson(json);
}
bool MindMapEditor::commitActiveEdit(bool keepEditing) { return d->view->finishTopicEdit(true, false, keepEditing); }
bool MindMapEditor::hasPendingEdit() const { return d->view->hasPendingEdit(); }
bool MindMapEditor::discardActiveEdit() { return !isSourceEditBusy() && d->view->finishTopicEdit(false); }
void MindMapEditor::setReadOnly(bool value) {
    if (isSourceEditBusy()) return;
    const QPointer<MindMapEditor> guard(this);
    const bool changed = value != d->controller->isReadOnly();
    if (changed) d->invalidateFormatting();
    if (!guard) return;
    d->controller->setReadOnly(value);
    if (!guard) return;
    if (d->controller->isReadOnly() && d->mutationDialog) d->mutationDialog->reject();
    if (guard) d->updateActions();
    if (guard && changed && value == d->controller->isReadOnly()) emit readOnlyChanged(value);
}
bool MindMapEditor::isReadOnly() const { return d->controller->isReadOnly(); }
void MindMapEditor::setBasicMode(bool value) {
    if (isSourceEditBusy() || value == d->controller->isBasicMode()) return;
    const QPointer<MindMapEditor> guard(this);
    d->controller->setBasicMode(value);
    if (!guard) return;
    d->invalidateFormatting();
    if (guard) d->updateActions();
}
bool MindMapEditor::isBasicMode() const { return d->controller->isBasicMode(); }
void MindMapEditor::setSourceEditHandler(SourceEditHandler handler, SourceEditApproval approve) {
    if (isSourceEditBusy()) return;
    d->view->cancelPendingTopicAcceptance();
    d->view->setSourceEditPending(false);
    const QPointer<MindMapEditor> guard(this);
    d->controller->setSourceEditHandler(std::move(handler), std::move(approve));
    if (!guard) return;
    d->invalidateFormatting();
    if (guard) d->updateActions();
}
bool MindMapEditor::hasSourceEditHandler() const { return d->controller->hasSourceEditHandler(); }
bool MindMapEditor::isSourceEditBusy() const { return d->controller->isSourceEditBusy(); }
void MindMapEditor::setSourceEditPending(bool pending) { d->view->setSourceEditPending(pending); }
void MindMapEditor::cancelPendingTopicAcceptance() { d->view->cancelPendingTopicAcceptance(); }
bool MindMapEditor::synchronizeSourceTopics(const QVector<OutlineEntry> &entries) {
    return d->controller->synchronizeSourceTopics(entries);
}
bool MindMapEditor::canUndo() const { return d->controller->canUndo(); }
bool MindMapEditor::canRedo() const { return d->controller->canRedo(); }
bool MindMapEditor::undo() { return d->controller->undo(); }
bool MindMapEditor::redo() { return d->controller->redo(); }
QByteArray MindMapEditor::nodeJson(const QString &id) const { return d->controller->nodeJson(id); }
bool MindMapEditor::updateNode(const QString &id, const QByteArray &patch) { return d->controller->updateNodeProperties(id, patch); }
QByteArray MindMapEditor::toJson() const { return d->controller->toJson(); }
QString MindMapEditor::toMarkdown() const { return d->controller->toMarkdown(); }
QString MindMapEditor::toHtml() const { return d->controller->toHtml(); }
bool MindMapEditor::renderMap(QPainter &painter, const QRectF &target) const { return d->controller->renderMap(painter, target); }
QString MindMapEditor::lastError() const { return d->controller->lastError(); }
QString MindMapEditor::resourceBasePath() const { return d->controller->resourceBasePath(); }
void MindMapEditor::provideImage(const QString &url, quint64 requestId, const QImage &image) { d->controller->provideImage(url, requestId, image); }
QImage MindMapEditor::cachedImage(const QString &url) const { return d->controller->cachedImage(url); }
void MindMapEditor::reloadImages() { d->controller->reloadImages(); }
void MindMapEditor::setResourceBasePath(const QString &path) { d->controller->setResourceBasePath(path); }
QString MindMapEditor::addNode(const QString &parent, const QString &topic, int index) { return d->controller->addNode(parent, topic, index); }
QStringList MindMapEditor::addNodes(const QString &parent, const QByteArray &nodesJson, int index) { return d->controller->addNodes(parent, nodesJson, index); }
bool MindMapEditor::renameNode(const QString &id, const QString &topic) { return d->controller->renameNode(id, topic); }
bool MindMapEditor::removeNode(const QString &id) { return d->controller->removeNode(id); }
bool MindMapEditor::moveNode(const QString &id, const QString &parent, int index) { return d->controller->moveNode(id, parent, index); }
bool MindMapEditor::setExpanded(const QString &id, bool expanded) { return d->controller->setExpanded(id, expanded); }
QString MindMapEditor::addLink(const QString &source, const QString &target, bool directed, const QString &topic) { return d->controller->addLink(source, target, directed, topic); }
bool MindMapEditor::updateLink(const QString &id, const QString &source, const QString &target, bool directed, const QString &topic) { return d->controller->updateLink(id, source, target, directed, topic); }
bool MindMapEditor::removeLink(const QString &id) { return d->controller->removeLink(id); }
QVector<OutlineEntry> MindMapEditor::outline() const { return d->controller->outline(); }
bool MindMapEditor::revealNode(const QString &id) { return d->controller->revealNode(id); }
bool MindMapEditor::focusNode(const QString &id) {
    const QPointer<MindMapEditor> guard(this);
    if (!isVisible() || !isEnabled() || !commitActiveEdit() || !guard) return false;
    const auto revision = d->controller->revision();
    const bool revealed = d->controller->revealNode(id);
    const auto current = [&] {
        return guard && isVisible() && isEnabled() && d->controller->revision() == revision &&
            d->controller->selectedNodeId() == id;
    };
    if (!revealed || !current()) return false;
    d->view->centerNode(id);
    if (!current()) return false;
    d->view->focusCanvas();
    return true;
}
FindResult MindMapEditor::findText(const QString &text, Qt::CaseSensitivity sensitivity, bool backward, bool incremental) {
    return d->controller->findText(text, sensitivity, backward, incremental);
}
void MindMapEditor::clearFind() { d->controller->clearFind(); }
bool MindMapEditor::isNodeVisible(const QString &id) const { return d->controller->isNodeVisible(id); }
bool MindMapEditor::selectNode(const QString &id) { return d->controller->selectNode(id); }
bool MindMapEditor::selectLink(const QString &id) { return d->controller->selectLink(id); }
void MindMapEditor::clearSelection() { d->controller->clearSelection(); }
QString MindMapEditor::selectedNodeId() const { return d->controller->selectedNodeId(); }
QStringList MindMapEditor::selectedNodeIds() const { return d->controller->selectedNodeIds(); }
QString MindMapEditor::selectedLinkId() const { return d->controller->selectedLinkId(); }
QString MindMapEditor::selectedText() const {
    if (const auto text = d->selectedInputText()) return *text;
    return d->controller->selectedText();
}
bool MindMapEditor::setLayoutDirection(LayoutDirection direction) { return d->controller->setLayoutDirection(direction); }
MindMapEditor::LayoutDirection MindMapEditor::layoutDirection() const { return d->controller->layoutDirection(); }
void MindMapEditor::fitToContents() { d->view->fitContents(); }
void MindMapEditor::fitToWidth() { d->view->fitWidth(); }
MindMapEditor::ZoomMode MindMapEditor::zoomMode() const { return d->view->zoomMode(); }
qreal MindMapEditor::zoomFactor() const { return d->view->transform().m11(); }
bool MindMapEditor::isZoomFit() const { return d->view->isZoomFit(); }
void MindMapEditor::zoom(qreal factor) { d->view->zoom(factor); }
void MindMapEditor::resetZoom() { d->view->resetZoom(); }
std::optional<QPointF> MindMapEditor::cameraCenter() const { return d->view->cameraCenter(); }
bool MindMapEditor::isCameraReady() const { return d->view->isCameraReady(); }
void MindMapEditor::setCameraCenter(const QPointF &center) { d->view->setCameraCenter(center); }
void MindMapEditor::scrollSteps(int horizontal, int vertical) { d->view->scrollSteps(horizontal, vertical); }
bool MindMapEditor::focusRoot() {
    const QPointer<MindMapEditor> guard(this);
    if (!commitActiveEdit() || !guard) return false;
    const auto nodes = d->controller->choices();
    if (!guard || nodes.empty() || !d->controller->selectNode(nodes.front().id)) return false;
    if (!guard) return true;
    d->view->centerNode(nodes.front().id);
    d->view->focusCanvas();
    return true;
}
}
