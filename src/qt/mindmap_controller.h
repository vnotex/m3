#ifndef M3_QT_MINDMAP_CONTROLLER_H
#define M3_QT_MINDMAP_CONTROLLER_H
#include "m3/qt/editor.h"
#include "m3/m3.h"
#include "presentation.h"
#include <QSet>
#include <QHash>
#include <QStringList>
#include <memory>
#include <optional>
#include <vector>

namespace m3::qt {
class MindMapView;
struct HtmlMap;
struct PreparedScene;
class MindMapController : public QObject {
    Q_OBJECT
public:
    explicit MindMapController(MindMapView &view, const EditorConfig &config, QObject *parent);
    QString resourceBasePath() const { return resourceBase; }
    void setResourceBasePath(const QString &path);
    void setUndoLimit(int limit);
    void setAutoRandomBranchColor(bool enabled) { autoRandomBranchColor = enabled; }
    void setSectionNumbering(bool enabled, const QString &pattern);
    void setReadOnly(bool value);
    bool isReadOnly() const { return readOnly; }
    void setBasicMode(bool value);
    bool isBasicMode() const { return basicMode; }
    bool topicOnly() const { return basicMode || bool(sourceEditHandler); }
    bool hasSourceEditHandler() const { return bool(sourceEditHandler); }
    bool isSourceEditBusy() const { return sourceEditBusy; }
    void setSourceEditHandler(SourceEditHandler handler, SourceEditApproval approve);
    bool synchronizeSourceTopics(const QVector<OutlineEntry> &entries);
    QString resolveResourceUrl(const QString &value) const;
    void provideImage(const QString &url, quint64 requestId, const QImage &image);
    QImage cachedImage(const QString &url) const;
    void reloadImages();
    bool newDocument(const QString &topic);
    bool loadJson(const QByteArray &json);
    bool canUndo() const {
        return !readOnly && !sourceEditBusy && historyCursor > 0 &&
            (!sourceEditHandler || history[historyCursor].sourceCommand.has_value()) &&
            (!basicMode || !history[historyCursor].changesNodeMetadata);
    }
    bool canRedo() const {
        return !readOnly && !sourceEditBusy && historyCursor + 1 < history.size() &&
            (!sourceEditHandler || history[historyCursor + 1].sourceCommand.has_value()) &&
            (!basicMode || !history[historyCursor + 1].changesNodeMetadata);
    }
    bool undo();
    bool redo();
    bool isRestoringHistory() const { return restoringHistory; }
    quint64 revision() const { return documentRevision; }
    quint64 documentGeneration() const { return documentEpoch; }
    QByteArray toJson();
    QByteArray nodeJson(const QString &id);
    QString selectedText();
    QByteArray copySelectedNodes();
    bool pasteNodes(const QString &parent, const QByteArray &json);
    QString toMarkdown();
    QString toHtml();
    bool renderMap(QPainter &painter, const QRectF &target);
    QString lastError() const { return error; }
    QString addNode(const QString &parent, const QString &topic, int index,
                    const QString &siblingId = {});
    QStringList addNodes(const QString &parent, const QByteArray &nodesJson, int index);
    bool duplicateNode(const QString &id);
    bool renameNode(const QString &id, const QString &topic);
    bool commitTopicEdit(const QString &id, const QString &draft, const QString &previousDraft);
    bool updateNodeProperties(const QString &id, const QByteArray &patch);
    bool removeNode(const QString &id);
    bool removeSelectedNodes();
    bool moveNode(const QString &id, const QString &parent, int index);
    bool setExpanded(const QString &id, bool expanded, bool recursive = false);
    QString addLink(const QString &source, const QString &target, bool directed, const QString &topic);
    bool updateLink(const QString &id, const QString &source, const QString &target, bool directed, const QString &topic);
    bool setLinkDirection(const QString &id, LinkDirection linkDirection);
    bool reconnectLink(const QString &id, bool source, const QString &original, const QString &node);
    bool commitLinkTopicEdit(const QString &id, const QString &topic);
    bool removeLink(const QString &id);
    QVector<OutlineEntry> outline();
    bool revealNode(const QString &id);
    FindResult findText(const QString &text, Qt::CaseSensitivity sensitivity, bool backward, bool incremental);
    void clearFind();
    bool isNodeVisible(const QString &id) const { return visibleNodes.contains(id); }
    bool selectNode(const QString &id);
    bool toggleNodeSelection(const QString &id);
    bool selectLink(const QString &id);
    void clearSelection();
    QString selectedNodeId() const { return selectedNodes.size() == 1 ? selectedNodes.front() : QString(); }
    QStringList selectedNodeIds() const { return selectedNodes; }
    QString selectedLinkId() const { return selectedLink; }
    bool setLayoutDirection(MindMapEditor::LayoutDirection direction);
    MindMapEditor::LayoutDirection layoutDirection() const { return direction; }
    std::vector<NodeChoice> choices();
    QStringList tagCandidates();
    NodeProperties nodeProperties(const QString &id);
    LinkPresentation linkChoice(const QString &id);
    void refreshAppearance();
signals:
    void documentChanged();
    void layoutDirectionChanged(m3::qt::MindMapEditor::LayoutDirection direction);
    void undoAvailable(bool available);
    void redoAvailable(bool available);
    void selectionChanged(const QString &nodeId, const QString &linkId);
    void errorOccurred(const QString &message);
    void commandSucceeded();
    void imageRequested(const QString &url, quint64 requestId);
private:
    using Map = std::unique_ptr<M3Mindmap, decltype(&m3_mindmap_destroy)>;
    Map model{nullptr, m3_mindmap_destroy};
    struct HistoryState {
        QByteArray json;
        QStringList nodes;
        QString link;
        // Marks the command that produced this snapshot, not its stored metadata.
        bool changesNodeMetadata = false;
        std::optional<SourceEditCommand> sourceCommand;
    };
    QByteArray currentSnapshot;
    std::vector<HistoryState> history;
    size_t historyCursor = 0;
    size_t undoLimit;
    const int initialVisibleLevels;
    quint64 documentRevision = 0;
    quint64 documentEpoch = 0;
    bool undoWasAvailable = false, redoWasAvailable = false, restoringHistory = false;
    void notifyHistoryAvailability();
    void trimHistory();
    bool restoreHistory(size_t cursor);
    MindMapView &view;
    QString error, selectedLink;
    QStringList selectedNodes;
    QString resourceBase;
    const bool resolveRelativeUrls;
    bool autoRandomBranchColor;
    bool autoSectionNumbering;
    QString sectionNumberPattern;
    bool readOnly = false;
    bool basicMode = false;
    SourceEditHandler sourceEditHandler;
    SourceEditApproval sourceEditApproval;
    bool sourceEditBusy = false;
    void setSourceEditBusy(bool busy);
    bool independentEdit();
    struct ImageResource {
        quint64 requestId = 0;
        QImage pixels;
        bool completed = false;
    };
    QHash<QString, ImageResource> imageResources;
    quint64 nextImageRequestId = 1, imageGeneration = 0;
    bool imageRequestsScheduled = false, imageRefreshScheduled = false;
    void scheduleImageRequests();
    void scheduleImageRefresh();
    QSet<QString> visibleNodes, visibleLinks;
    QSet<QString> collapsedNodes;
    struct FindTarget { QString id; bool link = false; };
    QString findQuery;
    Qt::CaseSensitivity findSensitivity = Qt::CaseSensitive;
    QVector<FindTarget> findMatches;
    int currentFindMatch = -1;
    bool findCacheValid = false;
    bool revealTarget(FindTarget target);
    MindMapEditor::LayoutDirection direction = MindMapEditor::LayoutDirection::Balanced;
    bool fail(const QString &message);
    bool writable();
    bool status(M3Status result);
    bool strings(std::initializer_list<QString> values);
    void success();
    QByteArray snapshot(const M3Mindmap *map);
    Presentation prepare(const QByteArray &json,
                         MindMapEditor::LayoutDirection requested, QSet<QString> &collapsed,
                         bool useImageCache = true, int initialLevels = 0, HtmlMap *html = nullptr);
    void install(Presentation presentation, bool resetCamera, std::unique_ptr<PreparedScene> scene = {},
                 bool preserveDraft = false);
    bool replace(Map candidate);
    bool commitChange(Map candidate, const QString &preferredNode, const QString &preferredLink = {},
                      bool changesNodeMetadata = false, const SourceEdit *sourceEdit = nullptr);
    template<typename Operation>
    bool transact(Operation &&operation,
                  const QString &preferredNode = {}, const QString &preferredLink = {},
                  bool changesNodeMetadata = false, const SourceEdit *sourceEdit = nullptr);
    bool finishChange(std::optional<Presentation> prepared = {}, bool resetCamera = false, bool restoring = false,
                      const QString &preferredNode = {}, const QString &preferredLink = {},
                      std::unique_ptr<PreparedScene> scene = {}, bool preserveDraft = false);
    void selection(QStringList nodes, QString link, bool ensureVisible = true);
    void restoreSelection();
};
}
#endif
