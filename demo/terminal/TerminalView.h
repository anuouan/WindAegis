#pragma once

#include "TerminalEmulator.h"

#include <QByteArray>
#include <QColor>
#include <QFont>
#include <QPoint>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>

class QContextMenuEvent;
class QScrollBar;

/// Interactive terminal widget: renders a TerminalEmulator, handles keyboard,
/// mouse (selection and mouse reporting), IME input, scrolling and zooming.
class TerminalView : public QWidget {
    Q_OBJECT

public:
    explicit TerminalView(QWidget *parent = nullptr);
    ~TerminalView() override;

    TerminalEmulator *emulator() const { return m_emulator; }

    int fontSize() const { return m_fontSize; }
    void setFontSize(int pointSize);
    void zoomIn() { setFontSize(m_fontSize + 1); }
    void zoomOut() { setFontSize(m_fontSize - 1); }
    void resetZoom() { setFontSize(10); }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

    QPoint cursorPosition() const { return QPoint(m_emulator->cursorColumn(), m_emulator->cursorRow()); }
    QString selectedText() const;
    bool hasSelection() const { return m_hasSelection; }

    struct SearchMatch {
        int line = 0;
        int startColumn = 0;
        int endColumn = 0;
    };

    QString searchQuery() const { return m_searchQuery; }
    bool isSearchCaseSensitive() const { return m_searchCaseSensitive; }
    int searchMatchCount() const { return m_searchMatches.size(); }
    /// Index of the active match within searchMatchCount(), or -1 when none.
    int currentSearchMatch() const { return m_currentSearchIndex; }
    const SearchMatch &searchMatchAt(int index) const { return m_searchMatches.at(index); }
    void setSearchQuery(const QString &query, bool caseSensitive);
    void clearSearch();

public slots:
    void findNext();
    void findPrevious();
    void copySelection();
    void pasteClipboard();
    void selectAll();
    void clearSelection();
    void clearScrollback();
    void resetTerminal();
    void focusTerminal();

signals:
    void dataWritten(const QByteArray &data);
    void titleChanged(const QString &title);
    void sizeInCharsChanged(int rows, int columns);
    void bell();
    void searchResultsChanged(int currentIndex, int totalCount);
    void findRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    bool event(QEvent *event) override;

private:
    void reloadFont();
    void updateMetrics();
    void positionScrollBar();
    void updateScrollBar();
    void onEmulatorChanged();
    void scheduleRepaint();
    void onRepaintTimeout();
    void recomputeSearch(bool preferViewport);
    void scrollToSearchMatch(int index);

    void drawLine(QPainter &p, int unifiedIndex, int screenRow);
    QColor resolveColor(quint32 color, bool foreground, bool bold, const QColor &background) const;

    void cellAt(const QPoint &pos, int *unifiedLine, int *column) const;
    QPoint cellToPoint(int unifiedLine, int column) const;
    bool isCellSelected(int unifiedLine, int column) const;
    void orderedSelection(int *startLine, int *startCol, int *endLine, int *endCol) const;
    void setSelectionAnchor(int unifiedLine, int column);
    void setSelectionEnd(int unifiedLine, int column);
    void selectWordAt(int unifiedLine, int column);

    void sendKeySequence(const QByteArray &sequence);
    void sendMouseEvent(int button, bool press, bool motion, const QPoint &pos, int modifiers);
    void sendWheelEvent(int button, const QPoint &pos);

    TerminalEmulator *m_emulator = nullptr;
    QScrollBar *m_scrollBar = nullptr;
    QTimer m_repaintTimer;
    QFont m_font;
    QFont m_boldFont;
    QFont m_italicFont;
    QFont m_boldItalicFont;
    int m_fontSize = 10;
    qreal m_cellWidth = 8.0;
    qreal m_cellHeight = 16.0;
    qreal m_ascent = 12.0;
    int m_scrollOffset = 0;
    int m_lastHistorySize = 0;

    // Selection (unified line indices, inclusive columns).
    bool m_hasSelection = false;
    bool m_selecting = false;
    int m_anchorLine = 0;
    int m_anchorColumn = 0;
    int m_endLine = 0;
    int m_endColumn = 0;

    // Mouse reporting state.
    int m_mousePressedButton = -1;
    QPoint m_lastMouseCell;

    // IME preedit.
    QString m_preedit;

    // Incremental search over scrollback and screen.
    QString m_searchQuery;
    bool m_searchCaseSensitive = false;
    QVector<SearchMatch> m_searchMatches;
    int m_currentSearchIndex = -1;
};
