#include <m3/qt/editor.h>
#include <m3/qt/emoji_line_edit.h>

#include <QApplication>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPointer>
#include <QVBoxLayout>

namespace {
bool check(bool condition, const char *message) {
    if (!condition) {
        qCritical("%s", message);
    }
    return condition;
}

bool checkEmojiPicker() {
    using m3::qt::EmojiLineEdit;
    const QString rocket = QString::fromUtf8("🚀");
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    auto *editor = new EmojiLineEdit(&host, EmojiLineEdit::PickerMode::Embedded);
    if (!check(editor->pickerWidget() != nullptr, "The public embedded picker is missing")) return false;
    layout->addWidget(editor);
    layout->addWidget(editor->pickerWidget());
    int confirmations = 0, textChanges = 0;
    QString selected, confirmedText;
    QObject::connect(editor, &QLineEdit::textChanged, &host, [&] { ++textChanges; });
    QObject::connect(editor, &EmojiLineEdit::emojiSelected, &host, [&](const QString &glyph) {
        ++confirmations;
        selected = glyph;
        confirmedText = editor->text();
    });
    editor->setText(QStringLiteral("first, rocket, last"));
    editor->setCursorPosition(13);
    host.resize(460, 420);
    host.show();
    editor->setFocus();
    QApplication::processEvents();
    if (!check(confirmations == 0, "Typing or opening the picker confirmed an emoji")) return false;
    QKeyEvent choose(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(editor, &choose);
    if (!check(confirmations == 1 && selected == rocket && textChanges == 2 &&
                   confirmedText == QStringLiteral("first, ") + rocket + QStringLiteral(", last") &&
                   editor->text() == confirmedText,
               "Catalog confirmation lost comma entries or emitted before textChanged")) return false;
    editor->setText(QStringLiteral("rocket"));
    editor->setCursorPosition(int(editor->text().size()));
    QApplication::sendEvent(editor, &choose);
    if (!check(confirmations == 2 && selected == rocket && editor->text() == rocket + QStringLiteral(", "),
               "Catalog confirmation no longer appends the comma separator")) return false;
    editor->setText(QStringLiteral("not-a-catalog-emoji"));
    QApplication::sendEvent(editor, &choose);
    QKeyEvent cancel(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(editor, &cancel);
    editor->clear();
    editor->dismissPopup();
    return check(confirmations == 2, "Unmatched input, cancellation or clearing confirmed an emoji");
}

bool checkEmojiPickerDestruction() {
    using m3::qt::EmojiLineEdit;
    QPointer<QWidget> host = new QWidget;
    auto *layout = new QVBoxLayout(host);
    QPointer<EmojiLineEdit> editor = new EmojiLineEdit(host, EmojiLineEdit::PickerMode::Embedded);
    layout->addWidget(editor);
    layout->addWidget(editor->pickerWidget());
    editor->setText(QStringLiteral("rocket"));
    host->resize(460, 420);
    host->show();
    editor->setFocus();
    QApplication::processEvents();
    editor->setCursorPosition(int(editor->text().size()));
    bool confirmed = false;
    QObject::connect(editor, &EmojiLineEdit::emojiSelected, host, [&](const QString &) {
        confirmed = true;
        delete host.data();
    });
    QKeyEvent choose(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(editor, &choose);
    const bool destroyed = !host && !editor;
    delete host.data();
    return check(destroyed && confirmed, "Confirmed selection did not release its owner safely");
}

QJsonObject record(const QJsonArray &records, const QString &id) {
    for (const auto &value : records) {
        const QJsonObject object = value.toObject();
        if (object.value(QStringLiteral("id")).toString() == id) {
            return object;
        }
    }
    return {};
}
}

int main(int argc, char **argv) {
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    }
    QApplication application(argc, argv);
    // Exercise public picker symbols and static resources before any MindMapEditor exists.
    if (!checkEmojiPicker() || !checkEmojiPickerDestruction()) return 1;
    m3::qt::EditorConfig config;
    config.shortcuts.addChild.clear();
    config.confirmSubtreeDeletion = false;
    m3::qt::MindMapEditor imported(config);
    const QJsonDocument independent = QJsonDocument::fromJson(imported.toJson());
    if (!check(independent.isObject(), "The independent editor did not initialize")) {
        return 1;
    }

    QByteArray retained;
    QString childId;
    QJsonDocument snapshot;
    {
        m3::qt::MindMapEditor source;
        if (!check(source.newDocument(QStringLiteral("Consumer root")), "Could not create a document")) {
            return 1;
        }
        childId = source.addNode(QStringLiteral("root"), QStringLiteral("Child 世界"));
        const QString linkId = source.addLink(QStringLiteral("root"), childId, true,
                                             QStringLiteral("<related>"));
        if (!check(!childId.isEmpty() && !linkId.isEmpty(), "Could not create the tiny graph") ||
            !check(source.renameNode(childId, QStringLiteral("Renamed 世界")), "Could not rename a node")) {
            return 1;
        }
        retained = source.toJson();
        snapshot = QJsonDocument::fromJson(retained);
        if (!check(!retained.isEmpty() && snapshot.isObject(), "Export did not produce a JSON object")) {
            return 1;
        }
        const QJsonObject document = snapshot.object();
        const QJsonArray nodes = document.value(QStringLiteral("nodes")).toArray();
        const QJsonArray links = document.value(QStringLiteral("crossLinks")).toArray();
        const QJsonObject child = record(nodes, childId);
        const QJsonObject root = record(nodes, QStringLiteral("root"));
        const QJsonObject link = record(links, linkId);
        if (!check(document.value(QStringLiteral("rootId")).toString() == QStringLiteral("root") &&
                       nodes.size() == 2 && links.size() == 1 &&
                       root.value(QStringLiteral("children")).toArray() == QJsonArray{childId} &&
                       child.value(QStringLiteral("topic")).toString() == QStringLiteral("Renamed 世界") &&
                       link.value(QStringLiteral("source")).toString() == QStringLiteral("root") &&
                       link.value(QStringLiteral("target")).toString() == childId &&
                       link.value(QStringLiteral("directed")).toBool() &&
                       link.value(QStringLiteral("topic")).toString() == QStringLiteral("<related>"),
                   "Export does not contain the edited graph")) {
            return 1;
        }
        if (!check(QJsonDocument::fromJson(imported.toJson()) == independent,
                   "Editing one widget changed the other widget") ||
            !check(imported.loadJson(retained), "Could not import the exported graph") ||
            !check(QJsonDocument::fromJson(imported.toJson()) == snapshot,
                   "The imported graph did not roundtrip") ||
            !check(source.renameNode(childId, QStringLiteral("Source only")),
                   "Could not edit the originating widget") ||
            !check(QJsonDocument::fromJson(imported.toJson()) == snapshot,
                   "Imported and originating widgets share mutable state")) {
            return 1;
        }
    }

    if (!check(imported.selectNode(childId) &&
                   imported.renameNode(childId, QStringLiteral("After source destruction")),
               "The imported widget did not outlive its source")) {
        return 1;
    }
    const QJsonDocument surviving = QJsonDocument::fromJson(imported.toJson());
    if (!check(record(surviving.object().value(QStringLiteral("nodes")).toArray(), childId)
                       .value(QStringLiteral("topic")).toString() == QStringLiteral("After source destruction"),
               "The surviving widget did not retain its edit") ||
        !check(imported.loadJson(retained) && QJsonDocument::fromJson(imported.toJson()) == snapshot,
               "The retained snapshot did not survive its originating widget")) {
        return 1;
    }
    return 0;
}
