#include "TerminalView.h"

#include "../Logging.h"
#include "../PerformanceMonitor.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QStyle>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {

const int kScrollBarWidth = 14;
const int kRepaintIntervalMs = 16;
const int kDefaultFontSize = 10;
const int kMinFontSize = 6;
const int kMaxFontSize = 28;

const QColor kDefaultBg(0x1E, 0x1E, 0x1E);
const QColor kDefaultFg(0xCC, 0xCC, 0xCC);
const QColor kCursorColor(0xFF, 0xFF, 0xFF);
const QColor kSelectionBg(0x26, 0x4F, 0x78);
const QColor kSelectionFg(0xFF, 0xFF, 0xFF);
const QColor kSearchMatchBg(0x6B, 0x53, 0x00);
const QColor kSearchMatchFg(0xFF, 0xFF, 0xFF);
const QColor kSearchCurrentBg(0xFF, 0xB4, 0x00);
const QColor kSearchCurrentFg(0x1E, 0x1E, 0x1E);

QColor paletteColor(quint8 index, bool bright)
{
    static const QRgb normal[8] = {
        qRgb(0x00, 0x00, 0x00), qRgb(0xcd, 0x31, 0x31), qRgb(0x0d, 0xbc, 0x79), qRgb(0xe5, 0xe5, 0x10),
        qRgb(0x24, 0x72, 0xc8), qRgb(0xbc, 0x3f, 0xbc), qRgb(0x11, 0xa8, 0xcd), qRgb(0xe5, 0xe5, 0xe5),
    };
    static const QRgb brightColors[8] = {
        qRgb(0x66, 0x66, 0x66), qRgb(0xf1, 0x4c, 0x4c), qRgb(0x23, 0xd1, 0x8b), qRgb(0xf5, 0xf5, 0x43),
        qRgb(0x3b, 0x8e, 0xea), qRgb(0xd6, 0x70, 0xd6), qRgb(0x29, 0xb8, 0xdb), qRgb(0xe5, 0xe5, 0xe5),
    };
    static const int levels[6] = { 0, 95, 135, 175, 215, 255 };

    if (index < 8)
        return QColor(bright ? brightColors[index] : normal[index]);
    if (index < 16)
        return QColor(brightColors[index - 8]);
    if (index < 232) {
        const int i = index - 16;
        return QColor(levels[(i / 36) % 6], levels[(i / 6) % 6], levels[i % 6]);
    }
    const int gray = 8 + 10 * (index - 232);
    return QColor(gray, gray, gray);
}

QColor blendColors(const QColor &foreground, const QColor &background, qreal alpha)
{
    const qreal inv = 1.0 - alpha;
    return QColor(int(foreground.red() * alpha + background.red() * inv),
                  int(foreground.green() * alpha + background.green() * inv),
                  int(foreground.blue() * alpha + background.blue() * inv));
}

} // namespace

TerminalView::TerminalView(QWidget *parent)
    : QWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_InputMethodEnabled, true);
    setMouseTracking(true);
    setCursor(Qt::IBeamCursor);
    setAutoFillBackground(false);

    m_emulator = new TerminalEmulator(24, 80, this);

    QSettings settings;
    m_fontSize = qBound(kMinFontSize, settings.value(QStringLiteral("terminal/fontSize"), kDefaultFontSize).toInt(),
                        kMaxFontSize);
    reloadFont();
    updateMetrics();

    m_scrollBar = new QScrollBar(Qt::Vertical, this);
    m_scrollBar->setRange(0, 0);
    m_scrollBar->setPageStep(m_emulator->rows());
    m_scrollBar->setSingleStep(1);
    m_scrollBar->hide();
    connect(m_scrollBar, &QScrollBar::valueChanged, this, [this](int value) {
        m_scrollOffset = qMax(0, value);
        update();
    });

    m_repaintTimer.setSingleShot(true);
    m_repaintTimer.setInterval(kRepaintIntervalMs);
    connect(&m_repaintTimer, &QTimer::timeout, this, &TerminalView::onRepaintTimeout);

    connect(m_emulator, &TerminalEmulator::changed, this, &TerminalView::onEmulatorChanged);
    connect(m_emulator, &TerminalEmulator::titleChanged, this, &TerminalView::titleChanged);
    connect(m_emulator, &TerminalEmulator::bell, this, &TerminalView::bell);
    connect(m_emulator, &TerminalEmulator::response, this, &TerminalView::dataWritten);
}

TerminalView::~TerminalView() = default;

void TerminalView::reloadFont()
{
    m_font = QFont(QStringLiteral("Consolas"));
    if (!QFontDatabase().families().contains(QStringLiteral("Consolas")))
        m_font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_font.setStyleHint(QFont::Monospace);
    m_font.setFixedPitch(true);
    m_font.setPointSize(m_fontSize);

    m_boldFont = m_font;
    m_boldFont.setBold(true);
    m_italicFont = m_font;
    m_italicFont.setItalic(true);
    m_boldItalicFont = m_boldFont;
    m_boldItalicFont.setItalic(true);
}

void TerminalView::updateMetrics()
{
    const QFontMetricsF fm(m_font);
    m_cellWidth = qMax(1.0, std::ceil(fm.horizontalAdvance(QLatin1Char('M'))));
    m_cellHeight = qMax(1.0, std::ceil(fm.lineSpacing()));
    m_ascent = fm.ascent() + (m_cellHeight - fm.height()) / 2.0;
}

void TerminalView::setFontSize(int pointSize)
{
    const int clamped = qBound(kMinFontSize, pointSize, kMaxFontSize);
    if (clamped == m_fontSize)
        return;
    m_fontSize = clamped;
    reloadFont();
    updateMetrics();

    QSettings settings;
    settings.setValue(QStringLiteral("terminal/fontSize"), m_fontSize);

    if (width() > 50 && height() > 50) {
        const int usable = qMax(1, width() - kScrollBarWidth);
        const int cols = qMax(1, int(usable / m_cellWidth));
        const int rows = qMax(1, int(height() / m_cellHeight));
        if (rows != m_emulator->rows() || cols != m_emulator->columns()) {
            m_emulator->resize(rows, cols);
            emit sizeInCharsChanged(rows, cols);
        }
    }
    updateScrollBar();
    update();
}

QSize TerminalView::sizeHint() const
{
    return QSize(int(m_cellWidth * 80) + kScrollBarWidth, int(m_cellHeight * 24));
}

QSize TerminalView::minimumSizeHint() const
{
    return QSize(int(m_cellWidth * 20) + kScrollBarWidth, int(m_cellHeight * 4));
}

void TerminalView::positionScrollBar()
{
    if (!m_scrollBar)
        return;
    m_scrollBar->setGeometry(width() - kScrollBarWidth, 0, kScrollBarWidth, height());
}

void TerminalView::updateScrollBar()
{
    if (!m_scrollBar)
        return;
    const int history = m_emulator->historySize();
    const bool visible = history > 0;
    if (m_scrollOffset > history)
        m_scrollOffset = history;
    m_scrollBar->setRange(0, history);
    m_scrollBar->setPageStep(qMax(1, m_emulator->rows()));
    m_scrollBar->setSingleStep(3);
    if (m_scrollBar->value() != m_scrollOffset) {
        const QSignalBlocker blocker(m_scrollBar);
        m_scrollBar->setValue(m_scrollOffset);
    }
    m_scrollBar->setVisible(visible);
    positionScrollBar();
}

void TerminalView::onEmulatorChanged()
{
    const int history = m_emulator->historySize();
    if (m_emulator->alternativeScreen()) {
        m_scrollOffset = 0;
    } else if (history != m_lastHistorySize) {
        if (m_scrollOffset > 0) {
            // Keep the view anchored on the same lines while history grows.
            m_scrollOffset += history - m_lastHistorySize;
            m_scrollOffset = qBound(0, m_scrollOffset, history);
        }
    }
    m_lastHistorySize = history;

    if (m_hasSelection) {
        const int maxLine = m_emulator->totalLines() - 1;
        if (m_endLine > maxLine || m_anchorLine > maxLine) {
            if (m_emulator->alternativeScreen() || m_endLine > maxLine + 1000)
                clearSelection();
            else {
                m_endLine = qMin(m_endLine, maxLine);
                m_anchorLine = qMin(m_anchorLine, maxLine);
            }
        }
    }

    updateScrollBar();
    if (!m_searchQuery.isEmpty())
        recomputeSearch(false);
    scheduleRepaint();
}

void TerminalView::scheduleRepaint()
{
    if (!m_repaintTimer.isActive())
        m_repaintTimer.start();
}

void TerminalView::onRepaintTimeout()
{
    update();
}

void TerminalView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    positionScrollBar();
    if (width() > 50 && height() > 50) {
        const int usable = qMax(1, width() - kScrollBarWidth);
        const int cols = qMax(1, int(usable / m_cellWidth));
        const int rows = qMax(1, int(height() / m_cellHeight));
        if (rows != m_emulator->rows() || cols != m_emulator->columns()) {
            m_emulator->resize(rows, cols);
            emit sizeInCharsChanged(rows, cols);
        }
    }
}

QColor TerminalView::resolveColor(quint32 color, bool foreground, bool bold, const QColor &background) const
{
    Q_UNUSED(background);
    if (TerminalEmulator::isDefaultColor(color))
        return foreground ? kDefaultFg : kDefaultBg;
    if (TerminalEmulator::isIndexedColor(color)) {
        const quint8 index = TerminalEmulator::colorIndex(color);
        return paletteColor(index, foreground && bold && index < 8);
    }
    if (TerminalEmulator::isRgbColor(color)) {
        quint8 r = 0, g = 0, b = 0;
        TerminalEmulator::colorRgb(color, &r, &g, &b);
        return QColor(r, g, b);
    }
    return foreground ? kDefaultFg : kDefaultBg;
}

void TerminalView::drawLine(QPainter &p, int unifiedIndex, int screenRow)
{
    const QVector<TerminalEmulator::Cell> &line = m_emulator->lineAt(unifiedIndex);
    const int columns = m_emulator->columns();
    const int history = m_emulator->historySize();
    const bool cursorVisible = m_emulator->cursorVisible();
    const int cursorLine = history + m_emulator->cursorRow();
    const int cursorCol = m_emulator->cursorColumn();
    const bool focused = hasFocus();
    const bool reverse = m_emulator->reverseVideo();
    const qreal top = screenRow * m_cellHeight;

    int matchBegin = 0;
    int matchEnd = 0;
    if (!m_searchMatches.isEmpty()) {
        const auto it = std::lower_bound(m_searchMatches.cbegin(), m_searchMatches.cend(), unifiedIndex,
                                         [](const SearchMatch &match, int line) { return match.line < line; });
        matchBegin = int(it - m_searchMatches.cbegin());
        matchEnd = matchBegin;
        while (matchEnd < m_searchMatches.size() && m_searchMatches.at(matchEnd).line == unifiedIndex)
            ++matchEnd;
    }

    const QFont *currentFont = nullptr;
    auto applyFont = [&](const QFont *font) {
        if (font != currentFont) {
            p.setFont(*font);
            currentFont = font;
        }
    };

    for (int col = 0; col < columns; ++col) {
        TerminalEmulator::Cell cell;
        if (col < line.size())
            cell = line.at(col);
        if (cell.width == 0)
            continue; // continuation of a wide character drawn by its leader

        const qreal left = col * m_cellWidth;
        const qreal cellW = m_cellWidth * (cell.width >= 2 ? 2 : 1);
        const bool bold = (cell.flags & TerminalEmulator::FlagBold) != 0;

        QColor fg = resolveColor(cell.fg, true, bold, kDefaultBg);
        QColor bg = resolveColor(cell.bg, false, false, kDefaultBg);
        if (reverse)
            qSwap(fg, bg);
        if (cell.flags & TerminalEmulator::FlagInverse)
            qSwap(fg, bg);
        if (cell.flags & TerminalEmulator::FlagDim)
            fg = blendColors(fg, bg, 0.6);
        if (cell.flags & TerminalEmulator::FlagHidden)
            fg = bg;

        if (m_hasSelection && isCellSelected(unifiedIndex, col)) {
            bg = kSelectionBg;
            fg = kSelectionFg;
        }

        for (int mi = matchBegin; mi < matchEnd; ++mi) {
            const SearchMatch &match = m_searchMatches.at(mi);
            if (col >= match.startColumn && col <= match.endColumn) {
                const bool current = mi == m_currentSearchIndex;
                bg = current ? kSearchCurrentBg : kSearchMatchBg;
                fg = current ? kSearchCurrentFg : kSearchMatchFg;
                break;
            }
        }

        const bool cursorCell = cursorVisible && unifiedIndex == cursorLine && col == cursorCol;
        if (cursorCell && focused) {
            bg = kCursorColor;
            fg = kDefaultBg;
        }

        if (bg != kDefaultBg || reverse)
            p.fillRect(QRectF(left, top, cellW, m_cellHeight), bg);

        const QRectF cellRect(left, top, cellW, m_cellHeight);
        if (cell.ch != U' ') {
            const QFont *font = &m_font;
            if (bold && (cell.flags & TerminalEmulator::FlagItalic))
                font = &m_boldItalicFont;
            else if (bold)
                font = &m_boldFont;
            else if (cell.flags & TerminalEmulator::FlagItalic)
                font = &m_italicFont;
            applyFont(font);

            const uint ucs = static_cast<uint>(cell.ch);
            const QString text = QString::fromUcs4(&ucs, 1);
            p.setPen(fg);
            p.drawText(QPointF(left, top + m_ascent), text);

            if (cell.flags & TerminalEmulator::FlagUnderline) {
                p.setPen(QPen(fg, 1));
                const qreal y = top + m_cellHeight - 1.5;
                p.drawLine(QPointF(left, y), QPointF(left + cellW, y));
            }
            if (cell.flags & TerminalEmulator::FlagStrike) {
                p.setPen(QPen(fg, 1));
                const qreal y = top + m_cellHeight / 2.0;
                p.drawLine(QPointF(left, y), QPointF(left + cellW, y));
            }
        }

        if (cursorCell && !focused) {
            p.setPen(QPen(kCursorColor, 1));
            p.setBrush(Qt::NoBrush);
            p.drawRect(cellRect.adjusted(0.5, 0.5, -0.5, -0.5));
        }
    }
}

void TerminalView::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QElapsedTimer paintTimer;
    paintTimer.start();
    QPainter p(this);
    const QColor background = m_emulator->reverseVideo() ? kDefaultFg : kDefaultBg;
    p.fillRect(rect(), background);

    const int rows = m_emulator->rows();
    const int history = m_emulator->historySize();
    const int firstVisible = history - m_scrollOffset;

    p.setClipRect(QRectF(0, 0, qMax(0, width() - (m_scrollBar && m_scrollBar->isVisible() ? kScrollBarWidth : 0)),
                         height()));

    for (int r = 0; r < rows; ++r) {
        const int unified = firstVisible + r;
        if (unified < 0 || unified >= m_emulator->totalLines())
            continue;
        drawLine(p, unified, r);
    }

    // IME preedit overlay at the cursor position.
    if (!m_preedit.isEmpty() && hasFocus()) {
        const int cursorLine = history + m_emulator->cursorRow();
        if (cursorLine >= firstVisible && cursorLine < firstVisible + rows) {
            const int screenRow = cursorLine - firstVisible;
            const qreal left = m_emulator->cursorColumn() * m_cellWidth;
            const qreal top = screenRow * m_cellHeight;
            const qreal w = m_preedit.size() * m_cellWidth;
            p.fillRect(QRectF(left, top, w, m_cellHeight), QColor(0x33, 0x33, 0x33));
            p.setFont(m_font);
            p.setPen(kCursorColor);
            p.drawText(QPointF(left, top + m_ascent), m_preedit);
            p.setPen(QPen(kCursorColor, 1));
            const qreal y = top + m_cellHeight - 1.5;
            p.drawLine(QPointF(left, y), QPointF(left + w, y));
        }
    }
    Perf::recordPaint(paintTimer.nsecsElapsed());
}

// ---------------------------------------------------------------------------
// Search
// ---------------------------------------------------------------------------

void TerminalView::setSearchQuery(const QString &query, bool caseSensitive)
{
    if (query == m_searchQuery && caseSensitive == m_searchCaseSensitive)
        return;
    m_searchQuery = query;
    m_searchCaseSensitive = caseSensitive;
    m_currentSearchIndex = -1;
    qDebug(lcUi()).noquote()
        << QStringLiteral("search query changed: length=%1 caseSensitive=%2")
               .arg(query.size())
               .arg(caseSensitive ? QStringLiteral("true") : QStringLiteral("false"));
    recomputeSearch(true);
    if (m_currentSearchIndex >= 0)
        scrollToSearchMatch(m_currentSearchIndex);
    update();
}

void TerminalView::clearSearch()
{
    if (m_searchQuery.isEmpty() && m_searchMatches.isEmpty() && m_currentSearchIndex < 0)
        return;
    m_searchQuery.clear();
    m_searchMatches.clear();
    m_currentSearchIndex = -1;
    update();
    emit searchResultsChanged(-1, 0);
}

void TerminalView::findNext()
{
    if (m_searchMatches.isEmpty())
        return;
    if (m_currentSearchIndex < 0 || m_currentSearchIndex >= m_searchMatches.size())
        m_currentSearchIndex = 0;
    else
        m_currentSearchIndex = (m_currentSearchIndex + 1) % m_searchMatches.size();
    scrollToSearchMatch(m_currentSearchIndex);
    update();
    emit searchResultsChanged(m_currentSearchIndex, m_searchMatches.size());
}

void TerminalView::findPrevious()
{
    if (m_searchMatches.isEmpty())
        return;
    if (m_currentSearchIndex < 0 || m_currentSearchIndex >= m_searchMatches.size())
        m_currentSearchIndex = m_searchMatches.size() - 1;
    else
        m_currentSearchIndex = (m_currentSearchIndex - 1 + m_searchMatches.size()) % m_searchMatches.size();
    scrollToSearchMatch(m_currentSearchIndex);
    update();
    emit searchResultsChanged(m_currentSearchIndex, m_searchMatches.size());
}

void TerminalView::recomputeSearch(bool preferViewport)
{
    QElapsedTimer searchTimer;
    searchTimer.start();
    SearchMatch previous;
    const bool hadCurrent = m_currentSearchIndex >= 0 && m_currentSearchIndex < m_searchMatches.size();
    if (hadCurrent)
        previous = m_searchMatches.at(m_currentSearchIndex);

    m_searchMatches.clear();

    if (m_searchQuery.isEmpty()) {
        m_currentSearchIndex = -1;
        Perf::recordSearch(searchTimer.nsecsElapsed(), 0);
        emit searchResultsChanged(-1, 0);
        return;
    }

    const int total = m_emulator->totalLines();
    const int columns = m_emulator->columns();
    const Qt::CaseSensitivity cs = m_searchCaseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const int queryLength = m_searchQuery.size();
    QString text;
    QVector<int> charColumns;
    QVector<int> charWidths;

    for (int lineIndex = 0; lineIndex < total; ++lineIndex) {
        const QVector<TerminalEmulator::Cell> &line = m_emulator->lineAt(lineIndex);
        text.clear();
        charColumns.clear();
        charWidths.clear();
        for (int col = 0; col < columns; ++col) {
            TerminalEmulator::Cell cell;
            if (col < line.size())
                cell = line.at(col);
            if (cell.width == 0)
                continue;
            uint codepoint = static_cast<uint>(cell.ch);
            if (codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF))
                codepoint = 0xFFFD;
            const QString glyph = QString::fromUcs4(&codepoint, 1);
            const int width = cell.width >= 2 ? 2 : 1;
            for (int i = 0; i < glyph.size(); ++i) {
                text.append(glyph.at(i));
                charColumns.append(col);
                charWidths.append(width);
            }
        }
        while (text.endsWith(QLatin1Char(' '))) {
            text.chop(1);
            charColumns.removeLast();
            charWidths.removeLast();
        }
        if (text.size() < queryLength)
            continue;

        int from = 0;
        while (from <= text.size() - queryLength) {
            const int found = text.indexOf(m_searchQuery, from, cs);
            if (found < 0)
                break;
            SearchMatch match;
            match.line = lineIndex;
            match.startColumn = charColumns.at(found);
            const int last = found + queryLength - 1;
            match.endColumn = charColumns.at(last) + charWidths.at(last) - 1;
            m_searchMatches.append(match);
            from = found + qMax(1, queryLength);
        }
    }

    if (m_searchMatches.isEmpty()) {
        m_currentSearchIndex = -1;
        Perf::recordSearch(searchTimer.nsecsElapsed(), 0);
        emit searchResultsChanged(-1, 0);
        return;
    }

    int chosen = -1;
    if (preferViewport) {
        const int firstVisible = m_emulator->historySize() - m_scrollOffset;
        for (int i = 0; i < m_searchMatches.size(); ++i) {
            if (m_searchMatches.at(i).line >= firstVisible) {
                chosen = i;
                break;
            }
        }
        if (chosen < 0)
            chosen = m_searchMatches.size() - 1;
    } else if (hadCurrent) {
        for (int i = 0; i < m_searchMatches.size(); ++i) {
            const SearchMatch &match = m_searchMatches.at(i);
            if (match.line == previous.line && match.startColumn == previous.startColumn) {
                chosen = i;
                break;
            }
        }
        if (chosen < 0)
            chosen = qBound(0, m_currentSearchIndex, m_searchMatches.size() - 1);
    } else {
        chosen = 0;
    }

    m_currentSearchIndex = chosen;
    Perf::recordSearch(searchTimer.nsecsElapsed(), m_searchMatches.size());
    emit searchResultsChanged(m_currentSearchIndex, m_searchMatches.size());
}

void TerminalView::scrollToSearchMatch(int index)
{
    if (index < 0 || index >= m_searchMatches.size())
        return;
    const int line = m_searchMatches.at(index).line;
    const int history = m_emulator->historySize();
    const int rows = qMax(1, m_emulator->rows());
    const int firstVisible = qBound(0, line - rows / 3, history);
    m_scrollOffset = qBound(0, history - firstVisible, history);
    if (m_scrollBar) {
        const QSignalBlocker blocker(m_scrollBar);
        m_scrollBar->setValue(m_scrollOffset);
    }
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

void TerminalView::orderedSelection(int *startLine, int *startCol, int *endLine, int *endCol) const
{
    bool forward = true;
    if (m_anchorLine > m_endLine)
        forward = false;
    else if (m_anchorLine == m_endLine && m_anchorColumn > m_endColumn)
        forward = false;
    if (forward) {
        *startLine = m_anchorLine;
        *startCol = m_anchorColumn;
        *endLine = m_endLine;
        *endCol = m_endColumn;
    } else {
        *startLine = m_endLine;
        *startCol = m_endColumn;
        *endLine = m_anchorLine;
        *endCol = m_anchorColumn;
    }
}

bool TerminalView::isCellSelected(int unifiedLine, int column) const
{
    if (!m_hasSelection)
        return false;
    int startLine, startCol, endLine, endCol;
    orderedSelection(&startLine, &startCol, &endLine, &endCol);
    if (unifiedLine < startLine || unifiedLine > endLine)
        return false;
    if (startLine == endLine)
        return column >= startCol && column <= endCol;
    if (unifiedLine == startLine)
        return column >= startCol;
    if (unifiedLine == endLine)
        return column <= endCol;
    return true;
}

QString TerminalView::selectedText() const
{
    if (!m_hasSelection)
        return QString();
    int startLine, startCol, endLine, endCol;
    orderedSelection(&startLine, &startCol, &endLine, &endCol);
    const int columns = m_emulator->columns();
    const int maxLine = m_emulator->totalLines() - 1;

    QStringList lines;
    for (int lineIndex = qMax(0, startLine); lineIndex <= qMin(endLine, maxLine); ++lineIndex) {
        const int from = (lineIndex == startLine) ? startCol : 0;
        const int to = (lineIndex == endLine) ? endCol : columns - 1;
        const QVector<TerminalEmulator::Cell> &cells = m_emulator->lineAt(lineIndex);
        QVector<uint> ucs;
        for (int c = qMax(0, from); c <= to && c < cells.size(); ++c) {
            const TerminalEmulator::Cell &cell = cells.at(c);
            if (cell.width == 0)
                continue;
            char32_t cp = cell.ch;
            if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
                cp = 0xFFFD;
            ucs.append(static_cast<uint>(cp));
        }
        QString text = QString::fromUcs4(ucs.constData(), ucs.size());
        while (text.endsWith(QLatin1Char(' ')))
            text.chop(1);
        lines.append(text);
    }
    return lines.join(QLatin1Char('\n'));
}

void TerminalView::setSelectionAnchor(int unifiedLine, int column)
{
    m_anchorLine = unifiedLine;
    m_anchorColumn = column;
    m_endLine = unifiedLine;
    m_endColumn = column;
    m_hasSelection = false; // becomes true once the endpoint moves
}

void TerminalView::setSelectionEnd(int unifiedLine, int column)
{
    m_endLine = unifiedLine;
    m_endColumn = column;
    m_hasSelection = (m_endLine != m_anchorLine || m_endColumn != m_anchorColumn);
    update();
}

void TerminalView::selectWordAt(int unifiedLine, int column)
{
    const QVector<TerminalEmulator::Cell> &cells = m_emulator->lineAt(unifiedLine);
    const int columns = m_emulator->columns();
    if (cells.isEmpty())
        return;

    auto isWordCell = [&cells](int c) {
        if (c < 0 || c >= cells.size())
            return false;
        const TerminalEmulator::Cell &cell = cells.at(c);
        const char32_t ch = cell.ch;
        if (ch == U' ' || ch == U'\t' || ch == 0)
            return false;
        return true;
    };

    column = qBound(0, column, columns - 1);
    if (column > 0 && column < cells.size() && cells.at(column).width == 0)
        --column; // inside a wide character
    if (!isWordCell(column)) {
        m_hasSelection = false;
        update();
        return;
    }
    int start = column;
    int end = column;
    while (start > 0 && isWordCell(start - 1))
        --start;
    while (end + 1 < columns && isWordCell(end + 1))
        ++end;
    if (end + 1 < cells.size() && cells.at(end + 1).width == 0)
        ++end; // include trailing half of a wide character

    m_anchorLine = unifiedLine;
    m_anchorColumn = start;
    m_endLine = unifiedLine;
    m_endColumn = end;
    m_hasSelection = true;
    m_selecting = false;
    update();
}

void TerminalView::selectAll()
{
    const int total = m_emulator->totalLines();
    if (total <= 0)
        return;
    m_anchorLine = 0;
    m_anchorColumn = 0;
    m_endLine = total - 1;
    m_endColumn = qMax(0, m_emulator->columns() - 1);
    m_hasSelection = true;
    m_selecting = false;
    update();
}

void TerminalView::clearSelection()
{
    m_hasSelection = false;
    m_selecting = false;
    update();
}

void TerminalView::copySelection()
{
    if (!m_hasSelection)
        return;
    const QString text = selectedText();
    if (!text.isEmpty())
        QApplication::clipboard()->setText(text);
}

void TerminalView::pasteClipboard()
{
    const QString text = QApplication::clipboard()->text();
    if (text.isEmpty())
        return;

    QString normalized = text;
    normalized.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
    normalized.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    QByteArray data = normalized.toUtf8();

    if (m_emulator->bracketedPaste()) {
        data.prepend("\x1b[200~");
        data.append("\x1b[201~");
    }
    emit dataWritten(data);
}

void TerminalView::clearScrollback()
{
    m_scrollOffset = 0;
    m_lastHistorySize = 0;
    m_hasSelection = false;
    m_emulator->clearScrollback();
    updateScrollBar();
    update();
}

void TerminalView::resetTerminal()
{
    clearSelection();
    m_scrollOffset = 0;
    m_emulator->reset(true);
    updateScrollBar();
    update();
}

void TerminalView::focusTerminal()
{
    setFocus(Qt::OtherFocusReason);
}

// ---------------------------------------------------------------------------
// Mouse
// ---------------------------------------------------------------------------

void TerminalView::cellAt(const QPoint &pos, int *unifiedLine, int *column) const
{
    const int columns = qMax(1, m_emulator->columns());
    const int rows = qMax(1, m_emulator->rows());
    const int col = qBound(0, int(pos.x() / m_cellWidth), columns - 1);
    const int row = qBound(0, int(pos.y() / m_cellHeight), rows - 1);
    const int history = m_emulator->historySize();
    const int firstVisible = history - m_scrollOffset;
    *unifiedLine = qBound(0, firstVisible + row, qMax(0, m_emulator->totalLines() - 1));
    *column = col;
}

QPoint TerminalView::cellToPoint(int unifiedLine, int column) const
{
    const int history = m_emulator->historySize();
    const int firstVisible = history - m_scrollOffset;
    const int screenRow = unifiedLine - firstVisible;
    return QPoint(int(column * m_cellWidth), int(screenRow * m_cellHeight));
}

void TerminalView::sendMouseEvent(int button, bool press, bool motion, const QPoint &pos, int modifiers)
{
    const int columns = qMax(1, m_emulator->columns());
    const int rows = qMax(1, m_emulator->rows());
    const int col = qBound(1, int(pos.x() / m_cellWidth) + 1, columns);
    const int row = qBound(1, int(pos.y() / m_cellHeight) + 1, rows);
    int modBits = 0;
    if (modifiers & Qt::ShiftModifier)
        modBits |= 4;
    if (modifiers & Qt::AltModifier)
        modBits |= 8;
    if (modifiers & Qt::ControlModifier)
        modBits |= 16;

    QByteArray out;
    if (m_emulator->mouseSgrMode()) {
        int code = modBits;
        if (motion)
            code += 32 + (button < 0 ? 3 : button);
        else
            code += (button < 0 ? 0 : button);
        out = QByteArray("\x1b[<") + QByteArray::number(code) + ';' + QByteArray::number(col) + ';'
              + QByteArray::number(row) + (press || motion ? 'M' : 'm');
    } else {
        const int legacyCol = qBound(1, col, 223);
        const int legacyRow = qBound(1, row, 223);
        int code = 0;
        if (!press && !motion)
            code = 3 + modBits;
        else if (motion)
            code = 32 + (button < 0 ? 3 : button) + modBits;
        else
            code = (button < 0 ? 0 : button) + modBits;
        out.append('\x1b');
        out.append('[');
        out.append('M');
        out.append(char(qMin(255, 32 + code)));
        out.append(char(qMin(255, 32 + legacyCol)));
        out.append(char(qMin(255, 32 + legacyRow)));
    }
    emit dataWritten(out);
}

void TerminalView::sendWheelEvent(int button, const QPoint &pos)
{
    const int columns = qMax(1, m_emulator->columns());
    const int rows = qMax(1, m_emulator->rows());
    const int col = qBound(1, int(pos.x() / m_cellWidth) + 1, columns);
    const int row = qBound(1, int(pos.y() / m_cellHeight) + 1, rows);

    QByteArray out;
    if (m_emulator->mouseSgrMode()) {
        out = QByteArray("\x1b[<") + QByteArray::number(button) + ';' + QByteArray::number(col) + ';'
              + QByteArray::number(row) + 'M';
    } else {
        const int legacyCol = qBound(1, col, 223);
        const int legacyRow = qBound(1, row, 223);
        out.append('\x1b');
        out.append('[');
        out.append('M');
        out.append(char(qMin(255, 32 + button)));
        out.append(char(qMin(255, 32 + legacyCol)));
        out.append(char(qMin(255, 32 + legacyRow)));
    }
    emit dataWritten(out);
}

void TerminalView::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;

    if (m_emulator->isMouseReporting() && !shift && event->button() != Qt::NoButton) {
        int button = -1;
        if (event->button() == Qt::LeftButton)
            button = 0;
        else if (event->button() == Qt::MiddleButton)
            button = 1;
        else if (event->button() == Qt::RightButton)
            button = 2;
        if (button >= 0) {
            m_mousePressedButton = button;
            int line = 0, col = 0;
            cellAt(event->pos(), &line, &col);
            m_lastMouseCell = QPoint(col, line);
            sendMouseEvent(button, true, false, event->pos(), int(event->modifiers()));
            event->accept();
            return;
        }
    }

    if (event->button() == Qt::LeftButton) {
        int line = 0, col = 0;
        cellAt(event->pos(), &line, &col);
        m_selecting = true;
        setSelectionAnchor(line, col);
        update();
    }
    event->accept();
}

void TerminalView::mouseMoveEvent(QMouseEvent *event)
{
    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
    if (m_emulator->isMouseReporting() && !shift) {
        int line = 0, col = 0;
        cellAt(event->pos(), &line, &col);
        const QPoint cell(col, line);
        const bool pressed = m_mousePressedButton >= 0;
        const bool wantMotion = m_emulator->mouseReportingMode() == 1003
                                || (m_emulator->mouseReportingMode() == 1002 && pressed);
        if (wantMotion && cell != m_lastMouseCell) {
            m_lastMouseCell = cell;
            sendMouseEvent(pressed ? m_mousePressedButton : -1, false, true, event->pos(), int(event->modifiers()));
        }
        event->accept();
        return;
    }

    if (m_selecting) {
        int line = 0, col = 0;
        cellAt(event->pos(), &line, &col);
        setSelectionEnd(line, col);
        event->accept();
        return;
    }

    if (m_mousePressedButton >= 0) {
        // Released outside without receiving the release event.
        m_mousePressedButton = -1;
    }
}

void TerminalView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_emulator->isMouseReporting() && m_mousePressedButton >= 0) {
        const int button = m_mousePressedButton;
        m_mousePressedButton = -1;
        sendMouseEvent(button, false, false, event->pos(), int(event->modifiers()));
        event->accept();
        return;
    }

    if (m_selecting) {
        m_selecting = false;
        int line = 0, col = 0;
        cellAt(event->pos(), &line, &col);
        if (line != m_anchorLine || col != m_anchorColumn) {
            setSelectionEnd(line, col);
        } else if (m_hasSelection) {
            // A plain click (without drag) after a double-click selection clears it.
            clearSelection();
        }
        event->accept();
    }
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    if (m_emulator->isMouseReporting() && !(event->modifiers() & Qt::ShiftModifier))
        return;
    int line = 0, col = 0;
    cellAt(event->pos(), &line, &col);
    selectWordAt(line, col);
    event->accept();
}

void TerminalView::wheelEvent(QWheelEvent *event)
{
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        event->ignore();
        return;
    }
    const int notches = delta > 0 ? qMax(1, delta / 120) : qMin(-1, delta / 120);
    const QPoint pos = event->position().toPoint();

    if (m_emulator->isMouseReporting() && !(event->modifiers() & Qt::ShiftModifier)) {
        for (int i = 0; i < qAbs(notches); ++i)
            sendWheelEvent(delta > 0 ? 64 : 65, pos);
        event->accept();
        return;
    }

    if (m_emulator->alternativeScreen()) {
        const QByteArray up = m_emulator->applicationCursorKeys() ? QByteArray("\x1bOA") : QByteArray("\x1b[A");
        const QByteArray down = m_emulator->applicationCursorKeys() ? QByteArray("\x1bOB") : QByteArray("\x1b[B");
        for (int i = 0; i < qAbs(notches) * 3; ++i)
            emit dataWritten(delta > 0 ? up : down);
        event->accept();
        return;
    }

    const int history = m_emulator->historySize();
    m_scrollOffset = qBound(0, m_scrollOffset + notches * 3, history);
    if (m_scrollBar) {
        const QSignalBlocker blocker(m_scrollBar);
        m_scrollBar->setValue(m_scrollOffset);
    }
    update();
    event->accept();
}

void TerminalView::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu(this);
    QAction *copy = menu.addAction(QStringLiteral("Copy"));
    copy->setEnabled(m_hasSelection);
    copy->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+C")));
    QAction *paste = menu.addAction(QStringLiteral("Paste"));
    paste->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+V")));
    QAction *selectAllAction = menu.addAction(QStringLiteral("Select All"));
    QAction *findAction = menu.addAction(QStringLiteral("Find…"));
    findAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
    menu.addSeparator();
    QAction *clearHistory = menu.addAction(QStringLiteral("Clear Scrollback"));
    clearHistory->setEnabled(m_emulator->historySize() > 0);
    QAction *reset = menu.addAction(QStringLiteral("Reset Terminal"));

    QAction *chosen = menu.exec(event->globalPos());
    if (chosen == copy)
        copySelection();
    else if (chosen == paste)
        pasteClipboard();
    else if (chosen == selectAllAction)
        selectAll();
    else if (chosen == findAction)
        emit findRequested();
    else if (chosen == clearHistory)
        clearScrollback();
    else if (chosen == reset)
        resetTerminal();
    event->accept();
}

void TerminalView::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    if (m_emulator->focusReporting())
        emit dataWritten(QByteArray("\x1b[I"));
    update();
}

void TerminalView::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    if (m_emulator->focusReporting())
        emit dataWritten(QByteArray("\x1b[O"));
    if (!m_preedit.isEmpty()) {
        m_preedit.clear();
        emit dataWritten(QByteArray());
    }
    update();
}

// ---------------------------------------------------------------------------
// IME
// ---------------------------------------------------------------------------

void TerminalView::inputMethodEvent(QInputMethodEvent *event)
{
    if (!event->commitString().isEmpty())
        emit dataWritten(event->commitString().toUtf8());
    m_preedit = event->preeditString();
    update();
    event->accept();
}

QVariant TerminalView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    switch (query) {
    case Qt::ImEnabled:
        return true;
    case Qt::ImCursorRectangle: {
        const int history = m_emulator->historySize();
        const int firstVisible = history - m_scrollOffset;
        const int cursorLine = history + m_emulator->cursorRow();
        const int screenRow = cursorLine - firstVisible;
        return QRectF(m_emulator->cursorColumn() * m_cellWidth, screenRow * m_cellHeight, m_cellWidth, m_cellHeight);
    }
    case Qt::ImFont:
        return m_font;
    case Qt::ImCursorPosition:
        return 0;
    case Qt::ImAnchorPosition:
        return 0;
    default:
        return QWidget::inputMethodQuery(query);
    }
}

// ---------------------------------------------------------------------------
// Keyboard
// ---------------------------------------------------------------------------

void TerminalView::sendKeySequence(const QByteArray &sequence)
{
    if (!sequence.isEmpty())
        emit dataWritten(sequence);
}

bool TerminalView::event(QEvent *event)
{
    if (event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        const bool tabKey = keyEvent->key() == Qt::Key_Tab || keyEvent->key() == Qt::Key_Backtab;
        if (tabKey && (keyEvent->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == 0) {
            keyPressEvent(keyEvent);
            return true;
        }
    }
    return QWidget::event(event);
}

void TerminalView::keyPressEvent(QKeyEvent *event)
{
    const Qt::KeyboardModifiers mods = event->modifiers();
    const int key = event->key();
    const bool shift = (mods & Qt::ShiftModifier) != 0;
    const bool ctrl = (mods & Qt::ControlModifier) != 0;
    const bool alt = (mods & Qt::AltModifier) != 0;

    if (mods & Qt::MetaModifier) {
        event->ignore();
        return;
    }

    auto modifierParameter = [&]() {
        return 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    };
    auto withAlt = [&](const QByteArray &sequence) {
        return alt ? QByteArray("\x1b") + sequence : sequence;
    };
    auto cursorFinal = [&](char finalChar) {
        const int param = modifierParameter();
        if (param == 1)
            return m_emulator->applicationCursorKeys() ? QByteArray("\x1bO") + finalChar
                                                       : QByteArray("\x1b[") + finalChar;
        return QByteArray("\x1b[1;") + QByteArray::number(param) + finalChar;
    };
    auto tildeKey = [&](int code) {
        const int param = modifierParameter();
        if (param == 1)
            return QByteArray("\x1b[") + QByteArray::number(code) + '~';
        return QByteArray("\x1b[") + QByteArray::number(code) + ';' + QByteArray::number(param) + '~';
    };
    auto functionKey = [&](char finalChar) {
        const int param = modifierParameter();
        if (param == 1)
            return QByteArray("\x1bO") + finalChar;
        return QByteArray("\x1b[1;") + QByteArray::number(param) + finalChar;
    };

    // AltGr (Ctrl+Alt) produces printable text on many layouts.
    if (ctrl && alt) {
        const QString text = event->text();
        if (!text.isEmpty() && text.at(0).unicode() >= 0x20) {
            sendKeySequence(text.toUtf8());
            event->accept();
            return;
        }
    }

    // Control characters.
    if (ctrl && !alt) {
        if (key >= Qt::Key_A && key <= Qt::Key_Z) {
            sendKeySequence(QByteArray(1, char(key - Qt::Key_A + 1)));
            event->accept();
            return;
        }
        switch (key) {
        case Qt::Key_At:
        case Qt::Key_Space:
        case Qt::Key_2:
            sendKeySequence(QByteArray(1, '\0'));
            event->accept();
            return;
        case Qt::Key_BracketLeft:
            sendKeySequence(QByteArray(1, '\x1b'));
            event->accept();
            return;
        case Qt::Key_Backslash:
            sendKeySequence(QByteArray(1, '\x1c'));
            event->accept();
            return;
        case Qt::Key_BracketRight:
            sendKeySequence(QByteArray(1, '\x1d'));
            event->accept();
            return;
        case Qt::Key_AsciiCircum:
        case Qt::Key_6:
            sendKeySequence(QByteArray(1, '\x1e'));
            event->accept();
            return;
        case Qt::Key_Underscore:
        case Qt::Key_Minus:
            sendKeySequence(QByteArray(1, '\x1f'));
            event->accept();
            return;
        case Qt::Key_Question:
            sendKeySequence(QByteArray(1, '\x7f'));
            event->accept();
            return;
        default:
            break;
        }
    }

    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        sendKeySequence(withAlt(QByteArray("\r")));
        event->accept();
        return;

    case Qt::Key_Backspace:
        sendKeySequence(withAlt(QByteArray("\x7f")));
        event->accept();
        return;

    case Qt::Key_Tab:
        sendKeySequence(withAlt(QByteArray("\t")));
        event->accept();
        return;

    case Qt::Key_Backtab:
        sendKeySequence(QByteArray("\x1b[Z"));
        event->accept();
        return;

    case Qt::Key_Escape:
        sendKeySequence(QByteArray("\x1b"));
        event->accept();
        return;

    case Qt::Key_Up:
        sendKeySequence(cursorFinal('A'));
        event->accept();
        return;
    case Qt::Key_Down:
        sendKeySequence(cursorFinal('B'));
        event->accept();
        return;
    case Qt::Key_Right:
        sendKeySequence(cursorFinal('C'));
        event->accept();
        return;
    case Qt::Key_Left:
        sendKeySequence(cursorFinal('D'));
        event->accept();
        return;
    case Qt::Key_Home:
        sendKeySequence(cursorFinal('H'));
        event->accept();
        return;
    case Qt::Key_End:
        sendKeySequence(cursorFinal('F'));
        event->accept();
        return;

    case Qt::Key_Insert:
        sendKeySequence(tildeKey(2));
        event->accept();
        return;
    case Qt::Key_Delete:
        sendKeySequence(tildeKey(3));
        event->accept();
        return;
    case Qt::Key_PageUp:
        sendKeySequence(tildeKey(5));
        event->accept();
        return;
    case Qt::Key_PageDown:
        sendKeySequence(tildeKey(6));
        event->accept();
        return;

    case Qt::Key_F1:
        sendKeySequence(functionKey('P'));
        event->accept();
        return;
    case Qt::Key_F2:
        sendKeySequence(functionKey('Q'));
        event->accept();
        return;
    case Qt::Key_F3:
        sendKeySequence(functionKey('R'));
        event->accept();
        return;
    case Qt::Key_F4:
        sendKeySequence(functionKey('S'));
        event->accept();
        return;
    case Qt::Key_F5:
        sendKeySequence(tildeKey(15));
        event->accept();
        return;
    case Qt::Key_F6:
        sendKeySequence(tildeKey(17));
        event->accept();
        return;
    case Qt::Key_F7:
        sendKeySequence(tildeKey(18));
        event->accept();
        return;
    case Qt::Key_F8:
        sendKeySequence(tildeKey(19));
        event->accept();
        return;
    case Qt::Key_F9:
        sendKeySequence(tildeKey(20));
        event->accept();
        return;
    case Qt::Key_F10:
        sendKeySequence(tildeKey(21));
        event->accept();
        return;
    case Qt::Key_F11:
        sendKeySequence(tildeKey(23));
        event->accept();
        return;
    case Qt::Key_F12:
        sendKeySequence(tildeKey(24));
        event->accept();
        return;

    default:
        break;
    }

    // Printable text (includes Alt+key as ESC prefix).
    const QString text = event->text();
    if (!text.isEmpty()) {
        const QChar first = text.at(0);
        if (first.unicode() >= 0x20 && first.unicode() != 0x7f) {
            const QByteArray utf8 = text.toUtf8();
            sendKeySequence(alt ? QByteArray("\x1b") + utf8 : utf8);
            event->accept();
            return;
        }
    }
    event->ignore();
}
