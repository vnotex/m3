#ifndef M3_QT_MINDMAP_VIEW_H
#define M3_QT_MINDMAP_VIEW_H
#include "m3/qt/editor.h"
#include "presentation.h"
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QHash>
#include <QKeySequence>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <functional>
#include <optional>

class QGraphicsTextItem;
class QFrame;
class QScrollArea;
class QPlainTextEdit;

namespace m3::qt {
struct HtmlMap;
// Private typed identity: node and cross-link IDs occupy separate namespaces.
enum class SelectionWidgetKind { None, Node, Link };
struct SelectionWidgetKey {
    SelectionWidgetKind kind = SelectionWidgetKind::None;
    QString id;
    bool operator==(const SelectionWidgetKey &other) const { return kind == other.kind && id == other.id; }
    bool operator!=(const SelectionWidgetKey &other) const { return !(*this == other); }
};
struct PreparedScene {
    std::unique_ptr<QGraphicsScene> scene;
    QHash<QString, QString> parents;
    QSet<QString> nodes, links;
    QPointF rootCenter;
    QString rootId;
};
class MindMapView : public QGraphicsView {
    Q_OBJECT
public:
    explicit MindMapView(QWidget *parent = nullptr, bool showTreeEdges = true);
    ~MindMapView() override;
    void setStyle(const EditorConfig::Style &style);
    void beginTopicEdit(const QString &id, const QList<QKeySequence> &acceptShortcuts);
    void beginLinkTopicEdit(const QString &id, const QList<QKeySequence> &acceptShortcuts);
    using TopicCommitHandler = std::function<bool(const QString &, const QString &, const QString &, bool)>;
    void setTopicCommitHandler(TopicCommitHandler handler);
    using MimeDataPredicate = std::function<bool(const QMimeData *)>;
    void setMimeDataPredicate(MimeDataPredicate predicate);
    bool finishTopicEdit(bool commit, bool restoreFocus = false, bool keepEditing = false);
    bool hasPendingEdit() const { return pendingEdit; }
    quint64 interactionGeneration() const { return gestureGeneration; }
    void setReadOnly(bool value);
    void setBasicMode(bool value);
    void setSourceOutlineMode(bool value);
    void setSourceEditBusy(bool value) { sourceEditBusy = value; }
    void setSourceEditPending(bool value);
    void cancelPendingTopicAcceptance();
    std::unique_ptr<PreparedScene> prepareScene(Presentation presentation) const;
    void install(std::unique_ptr<PreparedScene> prepared, bool resetCamera, bool preserveDraft = false);
    void prepare(NodePresentation &node) const;
    void install(Presentation presentation, bool resetCamera);
    void renderHtmlMap(Presentation presentation, HtmlMap &map) const;
    void renderMap(Presentation presentation, QPainter &painter, const QRectF &target) const;
    void showError(const QString &message);
    void setSelection(const QStringList &nodes, const QString &link);
    void setIncidentLinkHighlighting(const IncidentLinkHighlighting &policy);
    std::optional<QPoint> nodePopupPosition(const QString &id) const;
    void ensureNodeVisible(const QString &id, const QRect &occlusion = {});
    void ensureLinkVisible(const QString &id);
    void centerNode(const QString &id);
    std::optional<QPointF> cameraCenter() const;
    bool isCameraReady() const;
    void setCameraCenter(const QPointF &center);
    using ZoomMode = MindMapEditor::ZoomMode;
    void fitContents();
    void fitWidth();
    ZoomMode zoomMode() const { return currentZoomMode; }
    bool isZoomFit() const { return currentZoomMode != ZoomMode::Custom; }
    void zoom(qreal factor);
    void resetZoom();
    void scrollSteps(int horizontal, int vertical);
    struct NodeLink { QString nodeId; QString url; };
    NodeLink nodeLinkAt(const QPoint &position) const;
    QString nodeImageAt(const QPoint &position) const;
    QWidget *selectionWidget() const { return embeddedWidget.data(); }
    void setSelectionWidget(const SelectionWidgetKey &key, QWidget *widget);
    void retireSelectionWidget();
    bool measureSelectionWidget(bool appearance = false);
    bool selectionWidgetHasFocus() const;
    bool ownsSelectionWidgetObject(const QObject *object) const;
    bool hasNativeGesture() const;
    void focusCanvas(Qt::FocusReason reason = Qt::OtherFocusReason);
signals:
    void zoomChanged(qreal factor, bool fit);
    void cameraReady();
    void pendingEditChanged(bool pending);
    void linkCreationRequested(const QString &source, const QString &target);
    void linkEndpointChangeRequested(const QString &id, bool source, const QString &original, const QString &node);
    void topicEditingChanged(bool editing);
    void nodePicked(const QString &id);
    void nodeSelectionToggled(const QString &id);
    void nodeClicked(const QString &nodeId, bool dispatchHook);
    void nodeDoubleClicked(const QString &nodeId);
    void nodeLinkActivated(const QString &nodeId, const QString &url);
    void noteEditRequested(const QString &nodeId);
    void nodeImageActivated(const QString &nodeId, const QImage &image);
    void imageResizeRequested(const QString &nodeId, const QString &url, const QSizeF &originalSize, const QSizeF &size);
    void mimeDataDropped(const QString &nodeId, const QMimeData *source);
    void nodeMoveRequested(const QString &id, const QString &parent, int index);
    void linkPicked(const QString &id);
    void emptyPicked();
    void editRequested();
    void expansionRequested(const QString &id, bool expanded);
    void appearanceChanged();
    void selectionWidgetInvalidated();
    void nativeGestureFinished();
protected:
    bool event(QEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void drawForeground(QPainter *painter, const QRectF &rect) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;
private:
    QPointer<QWidget> embeddedWidget;
    QPointer<QFrame> widgetBubble;
    QPointer<QScrollArea> widgetScrollArea;
    QPointer<QWidget> widgetHost;
    SelectionWidgetKey widgetKey, selectedWidgetKey;
    QString pickedLinkId;
    QRectF pickedLinkAnchor;
    quint64 sceneGeneration = 0, pickedLinkSceneGeneration = 0;
    bool linkPickPressActive = false;
    QRectF widgetAnchorRectangle;
    QSize widgetSize, widgetHint, widgetRequestedSize;
    bool measuringWidget = false, positioningWidget = false, installingScene = false;
    void updateSelectionWidgetAnchor(const QGraphicsScene *target);
    void positionSelectionWidget();
    EditorConfig::Style style;
    QString resolvedFontFamily;
    void applyStyleFont();
    bool readOnly = false;
    const bool showTreeEdges;
    bool basicMode = false, sourceOutlineMode = false, sourceEditBusy = false;
    Qt::MouseButton panning = Qt::NoButton;
    QSet<QString> selectedNodes;
    // Keep invalid colors unresolved so replacement items use their current palette.
    IncidentLinkHighlighting incidentLinkHighlighting;
    bool suppressNodeDoubleClick = false;
    // Control clicks may synchronously move/rebuild nodes beneath the second press.
    std::optional<QPoint> nonBodyClickPosition;
    std::optional<QPoint> pointerPosition;
    bool pendingFit = false;
    std::optional<QPointF> pendingCenter;
    bool cameraScheduled = false;
    void schedulePendingCamera();
    ZoomMode currentZoomMode = ZoomMode::Custom;
    void fit(ZoomMode mode);
    QPointF panPosition;
    QHash<QString, QString> nodeParents;
    // The scene-owned link handle sits above every node, with the endpoint handles.
    // Its non-owning node pointer is current-scene-only and cleared with the handle.
    QGraphicsItem *nodeControlNode = nullptr;
    QGraphicsItem *linkCreationHandle = nullptr;
    QGraphicsItem *linkEndpointHandles[2] = {};
    QString reconnectedLinkId, originalEndpointId;
    QPoint reconnectPressPosition;
    QPointF reconnectOriginalPosition, reconnectFixedPosition;
    bool reconnectSource = false, reconnectDragging = false, suppressReconnectMenu = false;
    QString linkSourceId;
    QPoint linkCreationPressPosition;
    QPointF linkPreviewStart, linkPreviewEnd;
    bool linkCreating = false, suppressLinkContextMenu = false;
    QString pressedLinkNodeId, pressedLinkUrl;
    QPoint linkPressPosition;
    QString pressedNoteNodeId;
    QPoint notePressPosition;
    // A drag-away clears the target but still consumes this gesture through release.
    bool noteEditPressActive = false;
    // Document/policy replacement and interrupted gestures invalidate pending activation.
    quint64 gestureGeneration = 0;
    QString pressedNodeId;
    QPoint nodePressPosition;
    QString draggedNodeId, dropTargetId;
    QPoint dragPressPosition;
    bool nodeDragging = false;
    QString resizedNodeId, resizedImageUrl;
    QSizeF originalImageSize, resizedImageSize;
    QRectF initialImageRectangle;
    QPoint imagePressPosition;
    QPointF imagePressScenePosition;
    QGraphicsItem *resizedImageItem = nullptr;
    bool imageResizeDragging = false;
    enum class TopicKind { Node, Link };
    TopicKind editedKind = TopicKind::Node;
    bool topicLabelVisible = false;
    bool pendingEdit = false, finishingTopicEdit = false;
    bool sourceEditPending = false, topicAcceptancePending = false;
    quint64 topicAcceptanceGeneration = 0;
    void acceptTopicEdit();
    TopicCommitHandler topicCommitHandler;
    MimeDataPredicate mimeDataPredicate;
    void updatePendingEdit();
    QPointer<QPlainTextEdit> topicEditor;
    QList<QKeySequence> topicAcceptShortcuts;
    QPointer<QGraphicsTextItem> topicLabel;
    QString editedId, originalTopic, originalTopicDraft;
    Qt::FocusPolicy viewFocusPolicy = Qt::NoFocus, viewportFocusPolicy = Qt::NoFocus;
    static QGraphicsTextItem *findTopicLabel(QGraphicsScene *scene, const QString &id, TopicKind kind);
    void beginTopicEdit(TopicKind kind, const QString &id, const QList<QKeySequence> &acceptShortcuts);
    void updateTopicEditorGeometry();
    void clearNodeControls();
    QGraphicsItem *nodeControlOwner(const QGraphicsItem *handle) const;
    void clearLinkCreation();
    bool handleLinkCreationEvent(QEvent *event);
    void updateLinkCreation(const QPoint &position);
    QString linkTargetAt(const QPoint &position, const QString &excluded) const;
    void clearLinkReconnect();
    void clearLinkEndpointHandles();
    bool handleLinkReconnectEvent(QEvent *event);
    void updateLinkReconnect(const QPoint &position);
    QGraphicsItem *targetAt(const QPoint &position) const;
    void updatePanCursor(const QPoint &position);
    QString dropTargetAt(const QPoint &position) const;
    void setDropTarget(const QString &id);
    void clearImageResize();
    bool handleImageResizeEvent(QEvent *event);
    bool updateImageResize(const QPoint &position);
    void clearNodeLinkPress();
    bool handleNodeLinkEvent(QEvent *event);
    void clearNoteEditPress();
    bool handleNoteEditEvent(QEvent *event);
    QString nodeBodyAt(const QPoint &position) const;
    void beginNodeClickPress(const QString &id, QMouseEvent *event, quint64 generation);
    void clearNodeClickPress();
    void handleNodeClickEvent(QEvent *event);
    QString takeNodeClick(QMouseEvent *event);
    void clearNodeDrag();
    bool handleNodeDragEvent(QEvent *event);
    bool pick(QMouseEvent *event, bool activate);
    void preserveCenter(const QPointF &center);
};
}
#endif
