#include "TerminalEmulator.h"

#include <QString>

#include <algorithm>
#include <utility>

namespace {
constexpr int kMaxParams = 16;
constexpr int kMaxParamValue = 99999;
constexpr int kMaxOscLength = 8192;

inline bool isCombining(char32_t cp) {
	if (cp >= 0x0300 && cp <= 0x036F) return true;
	if (cp >= 0x1AB0 && cp <= 0x1AFF) return true;
	if (cp >= 0x1DC0 && cp <= 0x1DFF) return true;
	if (cp >= 0x20D0 && cp <= 0x20FF) return true;
	if (cp >= 0xFE00 && cp <= 0xFE0F) return true;
	if (cp >= 0xFE20 && cp <= 0xFE2F) return true;
	if (cp >= 0x200B && cp <= 0x200F) return true;
	if (cp == 0xFEFF || cp == 0x00AD) return true;
	return false;
}

void fixRowWide(QVector<TerminalEmulator::Cell> &row) {
	const int n = row.size();
	for (int c = 0; c < n; ++c) {
		TerminalEmulator::Cell &cell = row[c];
		if (cell.width == 0) {
			if (c == 0 || row[c - 1].width != 2) cell = TerminalEmulator::Cell();
		} else if (cell.width == 2) {
			if (c + 1 >= n) {
				cell = TerminalEmulator::Cell();
			} else if (row[c + 1].width != 0) {
				cell = TerminalEmulator::Cell();
			} else {
				++c; // skip the continuation cell
			}
		}
	}
}
} // namespace

int TerminalEmulator::charWidth(char32_t cp) {
	if (cp == 0) return 0;
	if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return 0;
	if (isCombining(cp)) return 0;
	if (cp >= 0x1100 && cp <= 0x115F) return 2;
	if (cp >= 0x2329 && cp <= 0x232A) return 2;
	if (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F) return 2;
	if (cp >= 0xAC00 && cp <= 0xD7A3) return 2;
	if (cp >= 0xF900 && cp <= 0xFAFF) return 2;
	if (cp >= 0xFE10 && cp <= 0xFE19) return 2;
	if (cp >= 0xFE30 && cp <= 0xFE6F) return 2;
	if (cp >= 0xFF00 && cp <= 0xFF60) return 2;
	if (cp >= 0xFFE0 && cp <= 0xFFE6) return 2;
	if (cp >= 0x1F300 && cp <= 0x1F64F) return 2;
	if (cp >= 0x1F900 && cp <= 0x1F9FF) return 2;
	if (cp >= 0x20000 && cp <= 0x3FFFD) return 2;
	return 1;
}

QString TerminalEmulator::textFromCodepoint(char32_t cp) {
	if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
	uint u = static_cast<uint>(cp);
	return QString::fromUcs4(&u, 1);
}

char32_t TerminalEmulator::translateDecSpecial(char32_t cp) {
	switch (cp) {
	case 0x60: return 0x25C6; // diamond
	case 0x61: return 0x2592; // checker board
	case 0x62: return 0x2409; // HT
	case 0x63: return 0x240C; // FF
	case 0x64: return 0x240D; // CR
	case 0x65: return 0x240A; // LF
	case 0x66: return 0x00B0; // degree
	case 0x67: return 0x00B1; // plus/minus
	case 0x68: return 0x2424; // NL
	case 0x69: return 0x240B; // VT
	case 0x6A: return 0x2518; // lower right corner
	case 0x6B: return 0x2510; // upper right corner
	case 0x6C: return 0x250C; // upper left corner
	case 0x6D: return 0x2514; // lower left corner
	case 0x6E: return 0x253C; // crossing lines
	case 0x6F: return 0x23BA; // scan line 1
	case 0x70: return 0x23BB; // scan line 3
	case 0x71: return 0x2500; // horizontal line
	case 0x72: return 0x23BC; // scan line 7
	case 0x73: return 0x23BD; // scan line 9
	case 0x74: return 0x251C; // left tee
	case 0x75: return 0x2524; // right tee
	case 0x76: return 0x2534; // bottom tee
	case 0x77: return 0x252C; // top tee
	case 0x78: return 0x2502; // vertical line
	case 0x79: return 0x2264; // less than or equal
	case 0x7A: return 0x2265; // greater than or equal
	case 0x7B: return 0x03C0; // pi
	case 0x7C: return 0x2260; // not equal
	case 0x7D: return 0x00A3; // sterling
	case 0x7E: return 0x00B7; // middle dot
	default: return cp;
	}
}

void TerminalEmulator::appendUtf8(QByteArray &out, char32_t cp) {
	if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
	if (cp < 0x80) {
		out.append(static_cast<char>(cp));
	} else if (cp < 0x800) {
		out.append(static_cast<char>(0xC0 | (cp >> 6)));
		out.append(static_cast<char>(0x80 | (cp & 0x3F)));
	} else if (cp < 0x10000) {
		out.append(static_cast<char>(0xE0 | (cp >> 12)));
		out.append(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
		out.append(static_cast<char>(0x80 | (cp & 0x3F)));
	} else {
		out.append(static_cast<char>(0xF0 | (cp >> 18)));
		out.append(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
		out.append(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
		out.append(static_cast<char>(0x80 | (cp & 0x3F)));
	}
}

TerminalEmulator::TerminalEmulator(int rows, int columns, QObject *parent)
	: QObject(parent) {
	m_rows = qMax(1, rows);
	const int cols = qMax(1, columns);
	m_mainScreen.resize(m_rows);
	for (int r = 0; r < m_rows; ++r) m_mainScreen[r] = QVector<Cell>(cols);
	m_altScreen.resize(m_rows);
	for (int r = 0; r < m_rows; ++r) m_altScreen[r] = QVector<Cell>(cols);
	for (int i = 0; i < kMaxParams; ++i) m_params[i] = 0;
	fullReset();
}

// ---------------------------------------------------------------------------
// Screen access
// ---------------------------------------------------------------------------

int TerminalEmulator::historySize() const {
	return m_altScreenActive ? 0 : static_cast<int>(m_history.size());
}

const QVector<TerminalEmulator::Cell> &TerminalEmulator::lineAt(int unifiedIndex) const {
	static const Row empty;
	if (m_altScreenActive) {
		if (unifiedIndex < 0 || unifiedIndex >= m_altScreen.size()) return empty;
		return m_altScreen.at(unifiedIndex);
	}
	if (unifiedIndex < 0) return empty;
	const int history = static_cast<int>(m_history.size());
	if (unifiedIndex < history) return m_history.at(static_cast<size_t>(unifiedIndex));
	const int screenRow = unifiedIndex - history;
	if (screenRow < 0 || screenRow >= m_mainScreen.size()) return empty;
	return m_mainScreen.at(screenRow);
}

QString TerminalEmulator::lineText(int unifiedIndex) const {
	const Row &row = lineAt(unifiedIndex);
	QVector<uint> ucs;
	ucs.reserve(row.size());
	for (const Cell &cell : row) {
		if (cell.width == 0) continue;
		char32_t cp = cell.ch;
		if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
		ucs.append(static_cast<uint>(cp));
	}
	QString text = QString::fromUcs4(ucs.constData(), ucs.size());
	while (text.endsWith(QLatin1Char(' '))) text.chop(1);
	return text;
}

QString TerminalEmulator::screenText() const {
	QStringList lines;
	lines.reserve(m_rows);
	const int base = historySize();
	for (int r = 0; r < m_rows; ++r) lines.append(lineText(base + r));
	return lines.join(QLatin1Char('\n'));
}

QString TerminalEmulator::fullText() const {
	const int total = totalLines();
	QStringList lines;
	lines.reserve(total);
	for (int r = 0; r < total; ++r) lines.append(lineText(r));
	return lines.join(QLatin1Char('\n'));
}

void TerminalEmulator::setScrollbackLimit(int lines) {
	m_scrollbackLimit = qMax(0, lines);
	while (static_cast<int>(m_history.size()) > m_scrollbackLimit) m_history.pop_front();
}

void TerminalEmulator::clearScrollback() {
	m_history.clear();
	++m_revision;
	emit changed();
}

// ---------------------------------------------------------------------------
// Row helpers
// ---------------------------------------------------------------------------

QVector<TerminalEmulator::Cell> TerminalEmulator::blankRow() const {
	return QVector<Cell>(columns());
}

TerminalEmulator::Cell TerminalEmulator::blankCell() const {
	return Cell();
}

TerminalEmulator::Cell TerminalEmulator::eraseCell() const {
	Cell cell;
	cell.bg = m_bg;
	return cell;
}

TerminalEmulator::Row &TerminalEmulator::activeScreenRow(int screenRow) {
	return m_altScreenActive ? m_altScreen[screenRow] : m_mainScreen[screenRow];
}

const TerminalEmulator::Row &TerminalEmulator::activeScreenRow(int screenRow) const {
	return m_altScreenActive ? m_altScreen.at(screenRow) : m_mainScreen.at(screenRow);
}

TerminalEmulator::Row &TerminalEmulator::activeRow(int row) {
	return activeScreenRow(row);
}

const TerminalEmulator::Row &TerminalEmulator::activeRow(int row) const {
	return activeScreenRow(row);
}

void TerminalEmulator::pushHistory(Row &&row) {
	if (m_scrollbackLimit <= 0) return;
	m_history.push_back(std::move(row));
	while (static_cast<int>(m_history.size()) > m_scrollbackLimit) m_history.pop_front();
}

// ---------------------------------------------------------------------------
// Reset
// ---------------------------------------------------------------------------

void TerminalEmulator::resetModes() {
	m_autoWrap = true;
	m_originMode = false;
	m_insertMode = false;
	m_appCursor = false;
	m_appKeypad = false;
	m_cursorVisible = true;
	m_bracketedPaste = false;
	m_reverseVideo = false;
	m_focusReporting = false;
	m_mouseMode = 0;
	m_mouseSgr = false;
	m_scrollTop = 0;
	m_scrollBottom = m_rows - 1;
}

void TerminalEmulator::fullReset() {
	m_mainScreen.fill(Row(columns()), m_rows);
	m_altScreen.fill(Row(columns()), m_rows);
	m_altScreenActive = false;
	m_history.clear();
	m_cursorRow = 0;
	m_cursorCol = 0;
	m_wrapPending = false;
	m_fg = DefaultColor;
	m_bg = DefaultColor;
	m_flags = 0;
	m_lastChar = U' ';
	m_lastCharWidth = 1;
	resetModes();
	m_charsetG0 = m_charsetG1 = m_charsetG2 = m_charsetG3 = CharsetAscii;
	m_gl = 0;
	m_singleShift = -1;
	m_savedCursor = SavedCursor();
	m_mainCursorBeforeAlt = SavedCursor();
	m_hasSavedAltReturn = false;
	m_tabStops.fill(false, columns());
	for (int c = 8; c < columns(); c += 8) m_tabStops[c] = true;
	m_state = StateGround;
	m_intermediates.clear();
	m_oscBuffer.clear();
	m_oscEscaped = false;
	m_utf8Codepoint = 0;
	m_utf8Remaining = 0;
	m_utf8Min = 0;
	m_utf8Invalid = false;
	clearParams();
	++m_revision;
}

void TerminalEmulator::reset(bool hard) {
	if (hard) {
		fullReset();
		emit changed();
	} else {
		softReset();
		emit changed();
	}
}

void TerminalEmulator::softReset() {
	m_insertMode = false;
	m_originMode = false;
	m_appCursor = false;
	m_appKeypad = false;
	m_autoWrap = true;
	m_cursorVisible = true;
	m_scrollTop = 0;
	m_scrollBottom = m_rows - 1;
	m_fg = DefaultColor;
	m_bg = DefaultColor;
	m_flags = 0;
	m_wrapPending = false;
	m_singleShift = -1;
	m_charsetG0 = m_charsetG1 = m_charsetG2 = m_charsetG3 = CharsetAscii;
	m_gl = 0;
	m_savedCursor = SavedCursor();
	clampCursor();
	++m_revision;
}

void TerminalEmulator::saveCursor() {
	SavedCursor &s = m_savedCursor;
	s.row = m_cursorRow;
	s.col = m_cursorCol;
	s.wrapPending = m_wrapPending;
	s.fg = m_fg;
	s.bg = m_bg;
	s.flags = m_flags;
	s.charsetG0 = m_charsetG0;
	s.charsetG1 = m_charsetG1;
	s.gl = m_gl;
	s.originMode = m_originMode;
	s.autoWrap = m_autoWrap;
}

void TerminalEmulator::restoreCursor() {
	const SavedCursor &s = m_savedCursor;
	m_cursorRow = s.row;
	m_cursorCol = s.col;
	m_wrapPending = s.wrapPending;
	m_fg = s.fg;
	m_bg = s.bg;
	m_flags = s.flags;
	m_charsetG0 = s.charsetG0;
	m_charsetG1 = s.charsetG1;
	m_gl = s.gl;
	m_originMode = s.originMode;
	m_autoWrap = s.autoWrap;
	clampCursor();
}

void TerminalEmulator::clampCursor() {
	m_cursorRow = qBound(0, m_cursorRow, m_rows - 1);
	m_cursorCol = qBound(0, m_cursorCol, qMax(0, columns() - 1));
}

void TerminalEmulator::goHome() {
	m_cursorRow = m_originMode ? m_scrollTop : 0;
	m_cursorCol = 0;
	m_wrapPending = false;
}

// ---------------------------------------------------------------------------
// Resize
// ---------------------------------------------------------------------------

void TerminalEmulator::resize(int newRows, int newCols) {
	newRows = qMax(1, newRows);
	newCols = qMax(1, newCols);
	const int curCols = columns();
	if (newRows == m_rows && newCols == curCols) return;

	// When the screen shrinks, push top rows into scrollback so the cursor
	// line stays visible.
	if (newRows < m_rows) {
		while (m_cursorRow >= newRows && !m_mainScreen.isEmpty()) {
			pushHistory(std::move(m_mainScreen[0]));
			m_mainScreen.removeFirst();
			--m_cursorRow;
		}
	}
	if (newRows < m_mainScreen.size()) {
		m_mainScreen.resize(newRows);
	} else {
		while (m_mainScreen.size() < newRows) m_mainScreen.append(Row(newCols));
	}
	if (newRows < m_altScreen.size()) {
		m_altScreen.resize(newRows);
	} else {
		while (m_altScreen.size() < newRows) m_altScreen.append(Row(newCols));
	}

	auto resizeRow = [newCols](Row &row) {
		if (row.size() == newCols) return;
		row.resize(newCols);
		if (newCols > 0 && row[newCols - 1].width == 2) row[newCols - 1] = Cell();
		fixRowWide(row);
	};
	for (Row &row : m_mainScreen) resizeRow(row);
	for (Row &row : m_altScreen) resizeRow(row);

	m_rows = newRows;
	m_tabStops.fill(false, newCols);
	for (int c = 8; c < newCols; c += 8) m_tabStops[c] = true;
	m_scrollTop = 0;
	m_scrollBottom = m_rows - 1;
	m_wrapPending = false;
	clampCursor();
	++m_revision;
	emit changed();
}

// ---------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------

void TerminalEmulator::clearParams() {
	m_paramCount = 0;
	m_currentParam = -1;
	m_paramOverflow = false;
}

int TerminalEmulator::paramAt(int index, int defaultValue) const {
	if (index >= 0 && index < m_paramCount) return m_params[index];
	return defaultValue;
}

int TerminalEmulator::paramOr(int index, int defaultValue) const {
	if (index >= 0 && index < m_paramCount && m_params[index] > 0) return m_params[index];
	return defaultValue;
}

void TerminalEmulator::feed(const QByteArray &data) {
	if (data.isEmpty()) return;
	const int n = data.size();
	const char *p = data.constData();
	for (int i = 0; i < n; ++i) processByte(static_cast<unsigned char>(p[i]));
	++m_revision;
	emit changed();
}

void TerminalEmulator::processByte(unsigned char byte) {
	switch (m_state) {
	case StateGround:
		if (byte == 0x1B) {
			m_utf8Remaining = 0;
			m_utf8Invalid = false;
			m_state = StateEscape;
			m_intermediates.clear();
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			m_utf8Remaining = 0;
			return;
		}
		if (byte < 0x20) {
			m_utf8Remaining = 0;
			m_utf8Invalid = false;
			handleControl(byte);
			return;
		}
		if (byte == 0x7F) return;
		if (byte < 0x80) {
			m_utf8Remaining = 0;
			m_utf8Invalid = false;
			handlePrintable(byte, true);
			return;
		}
		// UTF-8 multibyte decoding.
		if (m_utf8Remaining == 0) {
			if ((byte & 0xE0) == 0xC0) {
				m_utf8Codepoint = byte & 0x1Fu;
				m_utf8Remaining = 1;
				m_utf8Min = 0x80;
			} else if ((byte & 0xF0) == 0xE0) {
				m_utf8Codepoint = byte & 0x0Fu;
				m_utf8Remaining = 2;
				m_utf8Min = 0x800;
			} else if ((byte & 0xF8) == 0xF0) {
				m_utf8Codepoint = byte & 0x07u;
				m_utf8Remaining = 3;
				m_utf8Min = 0x10000;
			} else {
				handlePrintable(0xFFFD, false);
			}
			return;
		}
		if ((byte & 0xC0) == 0x80) {
			m_utf8Codepoint = (m_utf8Codepoint << 6) | (byte & 0x3Fu);
			if (--m_utf8Remaining == 0) {
				char32_t cp = m_utf8Codepoint;
				if (cp < static_cast<char32_t>(m_utf8Min) || cp > 0x10FFFF ||
				    (cp >= 0xD800 && cp <= 0xDFFF))
					cp = 0xFFFD;
				handlePrintable(cp, true);
			}
			return;
		}
		// Invalid continuation: emit a replacement char and reprocess this byte.
		m_utf8Remaining = 0;
		handlePrintable(0xFFFD, false);
		processByte(byte);
		return;

	case StateEscape:
		if (byte == 0x1B) {
			m_intermediates.clear();
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			m_state = StateGround;
			m_intermediates.clear();
			return;
		}
		if (byte < 0x20) {
			handleControl(byte);
			return;
		}
		if (byte == 0x7F) return;
		if (byte >= 0x20 && byte <= 0x2F) {
			m_intermediates.append(static_cast<char>(byte));
			m_state = StateEscapeIntermediate;
			return;
		}
		if (byte == '[') {
			m_state = StateCsiEntry;
			m_intermediates.clear();
			clearParams();
			m_privatePrefix = 0;
			return;
		}
		if (byte == ']') {
			m_state = StateOsc;
			m_oscBuffer.clear();
			m_oscEscaped = false;
			return;
		}
		if (byte == 'P' || byte == 'X' || byte == '^' || byte == '_') {
			m_state = StateStringIgnore;
			return;
		}
		if (byte >= 0x30 && byte <= 0x7E) {
			const QByteArray intermediates = m_intermediates;
			m_intermediates.clear();
			m_state = StateGround;
			dispatchEsc(byte, intermediates);
			return;
		}
		m_state = StateGround;
		return;

	case StateEscapeIntermediate:
		if (byte == 0x1B) {
			m_intermediates.clear();
			m_state = StateEscape;
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			m_intermediates.clear();
			m_state = StateGround;
			return;
		}
		if (byte < 0x20) {
			handleControl(byte);
			return;
		}
		if (byte == 0x7F) return;
		if (byte >= 0x20 && byte <= 0x2F) {
			if (m_intermediates.size() < 4) m_intermediates.append(static_cast<char>(byte));
			return;
		}
		if (byte >= 0x30 && byte <= 0x7E) {
			const QByteArray intermediates = m_intermediates;
			m_intermediates.clear();
			m_state = StateGround;
			dispatchEsc(byte, intermediates);
			return;
		}
		m_intermediates.clear();
		m_state = StateGround;
		return;

	case StateCsiEntry:
		if (byte == 0x1B) {
			clearParams();
			m_intermediates.clear();
			m_state = StateEscape;
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			clearParams();
			m_state = StateGround;
			return;
		}
		if (byte < 0x20) {
			handleControl(byte);
			return;
		}
		if (byte == 0x7F) return;
		if (byte >= 0x3C && byte <= 0x3F) {
			m_privatePrefix = static_cast<char>(byte);
			m_state = StateCsiParam;
			return;
		}
		if ((byte >= '0' && byte <= '9') || byte == ';' || byte == ':') {
			m_state = StateCsiParam;
			if (byte == ';' || byte == ':') {
				if (m_paramCount < kMaxParams)
					m_params[m_paramCount++] = 0;
				else
					m_paramOverflow = true;
				m_currentParam = -1;
			} else {
				m_currentParam = byte - '0';
			}
			return;
		}
		if (byte >= 0x20 && byte <= 0x2F) {
			m_intermediates.append(static_cast<char>(byte));
			m_state = StateCsiIntermediate;
			return;
		}
		if (byte >= 0x40 && byte <= 0x7E) {
			// CSI sequence with no parameters at all (e.g. ESC[H, ESC[J,
			// ESC[K, ESC[m, ESC[r, ESC[A). Dispatch with default params.
			clearParams();
			m_privatePrefix = 0;
			m_state = StateGround;
			handleCsiDispatch(byte);
			return;
		}
		m_state = StateCsiIgnore;
		return;

	case StateCsiParam:
		if (byte == 0x1B) {
			clearParams();
			m_intermediates.clear();
			m_state = StateEscape;
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			clearParams();
			m_state = StateGround;
			return;
		}
		if (byte < 0x20) {
			handleControl(byte);
			return;
		}
		if (byte == 0x7F) return;
		if (byte >= '0' && byte <= '9') {
			if (m_currentParam < 0) m_currentParam = 0;
			if (m_currentParam < kMaxParamValue) m_currentParam = m_currentParam * 10 + (byte - '0');
			return;
		}
		if (byte == ';' || byte == ':') {
			if (m_paramCount < kMaxParams)
				m_params[m_paramCount++] = (m_currentParam < 0) ? 0 : m_currentParam;
			else
				m_paramOverflow = true;
			m_currentParam = -1;
			return;
		}
		if (byte >= 0x20 && byte <= 0x2F) {
			m_intermediates.append(static_cast<char>(byte));
			m_state = StateCsiIntermediate;
			return;
		}
		if (byte >= 0x40 && byte <= 0x7E) {
			if (m_currentParam >= 0 && m_paramCount < kMaxParams) m_params[m_paramCount++] = m_currentParam;
			m_currentParam = -1;
			m_state = StateGround;
			handleCsiDispatch(byte);
			return;
		}
		m_state = StateCsiIgnore;
		return;

	case StateCsiIntermediate:
		if (byte == 0x1B) {
			clearParams();
			m_intermediates.clear();
			m_state = StateEscape;
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			clearParams();
			m_intermediates.clear();
			m_state = StateGround;
			return;
		}
		if (byte < 0x20) {
			handleControl(byte);
			return;
		}
		if (byte == 0x7F) return;
		if (byte >= 0x20 && byte <= 0x2F) {
			if (m_intermediates.size() < 4) m_intermediates.append(static_cast<char>(byte));
			return;
		}
		if (byte >= '0' && byte <= '?') {
			m_state = StateCsiIgnore;
			return;
		}
		if (byte >= 0x40 && byte <= 0x7E) {
			if (m_currentParam >= 0 && m_paramCount < kMaxParams) m_params[m_paramCount++] = m_currentParam;
			m_currentParam = -1;
			m_state = StateGround;
			handleCsiDispatch(byte);
			return;
		}
		m_state = StateCsiIgnore;
		return;

	case StateCsiIgnore:
		if (byte == 0x1B) {
			clearParams();
			m_intermediates.clear();
			m_state = StateEscape;
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			clearParams();
			m_state = StateGround;
			return;
		}
		if (byte < 0x20) {
			handleControl(byte);
			return;
		}
		if (byte >= 0x40 && byte <= 0x7E) {
			clearParams();
			m_state = StateGround;
		}
		return;

	case StateOsc:
		if (byte == 0x07) {
			handleOsc(m_oscBuffer);
			m_oscBuffer.clear();
			m_state = StateGround;
			return;
		}
		if (byte == 0x1B) {
			m_oscEscaped = true;
			m_state = StateOscEscape;
			return;
		}
		if (byte == 0x18 || byte == 0x1A) {
			m_oscBuffer.clear();
			m_state = StateGround;
			return;
		}
		if (m_oscBuffer.size() < kMaxOscLength) m_oscBuffer.append(static_cast<char>(byte));
		return;

	case StateOscEscape:
		if (byte == '\\') {
			handleOsc(m_oscBuffer);
			m_oscBuffer.clear();
			m_state = StateGround;
			return;
		}
		if (byte == 0x1B) return;
		// Unterminated OSC: dispatch what we have and reprocess in ground state.
		handleOsc(m_oscBuffer);
		m_oscBuffer.clear();
		m_state = StateGround;
		processByte(byte);
		return;

	case StateStringIgnore:
		if (byte == 0x1B) {
			m_state = StateStringIgnoreEscape;
			return;
		}
		if (byte == 0x18 || byte == 0x1A) m_state = StateGround;
		return;

	case StateStringIgnoreEscape:
		if (byte == '\\') {
			m_state = StateGround;
			return;
		}
		if (byte == 0x1B) return;
		m_state = StateStringIgnore;
		return;
	}
}

void TerminalEmulator::handleControl(unsigned char byte) {
	switch (byte) {
	case 0x07: emit bell(); break;
	case 0x08:
		if (m_wrapPending) {
			m_wrapPending = false;
		} else if (m_cursorCol > 0) {
			--m_cursorCol;
		}
		break;
	case 0x09:
		m_wrapPending = false;
		tabForward(1);
		break;
	case 0x0A:
	case 0x0B:
	case 0x0C:
		indexDown();
		break;
	case 0x0D:
		m_cursorCol = 0;
		m_wrapPending = false;
		break;
	case 0x0E: m_gl = 1; break;
	case 0x0F: m_gl = 0; break;
	default: break;
	}
}

void TerminalEmulator::handlePrintable(char32_t codepoint, bool applyCharset) {
	if (applyCharset) {
		int charset = CharsetAscii;
		if (m_singleShift >= 0) {
			charset = (m_singleShift == 2) ? m_charsetG2 : m_charsetG3;
			m_singleShift = -1;
		} else {
			switch (m_gl) {
			case 1: charset = m_charsetG1; break;
			case 2: charset = m_charsetG2; break;
			case 3: charset = m_charsetG3; break;
			default: charset = m_charsetG0; break;
			}
		}
		if (charset == CharsetDecSpecial) codepoint = translateDecSpecial(codepoint);
	}
	if (codepoint == 0) return;
	putChar(codepoint);
}

void TerminalEmulator::handleOsc(const QByteArray &payload) {
	if (payload.isEmpty()) return;
	const int sep = payload.indexOf(';');
	const QByteArray code = (sep >= 0) ? payload.left(sep) : payload;
	if (code == "0" || code == "2") {
		const QString title = (sep >= 0) ? QString::fromUtf8(payload.mid(sep + 1)) : QString();
		if (title != m_title) {
			m_title = title;
			emit titleChanged(m_title);
		}
	}
}

void TerminalEmulator::dispatchEsc(unsigned char finalByte, const QByteArray &intermediates) {
	if (!intermediates.isEmpty()) {
		const char prefix = intermediates.at(0);
		if (prefix == '(' || prefix == ')' || prefix == '*' || prefix == '+') {
			const int cs = (finalByte == '0') ? CharsetDecSpecial : CharsetAscii;
			switch (prefix) {
			case '(': m_charsetG0 = cs; break;
			case ')': m_charsetG1 = cs; break;
			case '*': m_charsetG2 = cs; break;
			case '+': m_charsetG3 = cs; break;
			default: break;
			}
			return;
		}
		if (prefix == '#') {
			if (finalByte == '8') { // DECALN
				for (int r = 0; r < m_rows; ++r) {
					Row &row = activeRow(r);
					for (int c = 0; c < row.size(); ++c) {
						Cell cell;
						cell.ch = U'E';
						row[c] = cell;
					}
				}
				m_cursorRow = 0;
				m_cursorCol = 0;
				m_wrapPending = false;
			}
			return;
		}
		return;
	}
	switch (finalByte) {
	case '7': saveCursor(); break;
	case '8': restoreCursor(); break;
	case 'D':
		m_wrapPending = false;
		indexDown();
		break;
	case 'E':
		m_wrapPending = false;
		m_cursorCol = 0;
		indexDown();
		break;
	case 'M': reverseIndexUp(); break;
	case 'H':
		if (m_cursorCol < m_tabStops.size()) m_tabStops[m_cursorCol] = true;
		break;
	case 'c': fullReset(); break;
	case '=': m_appKeypad = true; break;
	case '>': m_appKeypad = false; break;
	case 'N': m_singleShift = 2; break;
	case 'O': m_singleShift = 3; break;
	case '\\': break; // ST
	case 'n': m_gl = 2; break; // LS2
	case 'o': m_gl = 3; break; // LS3
	case '~': m_gl = 1; break; // LS1R
	case '}': m_gl = 2; break; // LS2R
	case '|': m_gl = 3; break; // LS3R
	default: break;
	}
}

void TerminalEmulator::handleCsiDispatch(unsigned char finalByte) {
	const int cols = columns();

	if (!m_intermediates.isEmpty()) {
		if (finalByte == 'p' && m_intermediates.contains('!')) {
			softReset(); // DECSTR
		}
		return;
	}

	const bool priv = (m_privatePrefix == '?');

	switch (finalByte) {
	case '@':
		insertCells(paramOr(0, 1));
		break;
	case 'A': {
		const int n = paramOr(0, 1);
		const int top = (m_cursorRow >= m_scrollTop) ? m_scrollTop : 0;
		m_cursorRow = qMax(top, m_cursorRow - n);
		m_wrapPending = false;
		break;
	}
	case 'B':
	case 'e': {
		const int n = paramOr(0, 1);
		const int bottom = (m_cursorRow <= m_scrollBottom) ? m_scrollBottom : m_rows - 1;
		m_cursorRow = qMin(bottom, m_cursorRow + n);
		m_wrapPending = false;
		break;
	}
	case 'C':
	case 'a':
		m_cursorCol = qMin(cols - 1, m_cursorCol + paramOr(0, 1));
		m_wrapPending = false;
		break;
	case 'D':
		m_cursorCol = qMax(0, m_cursorCol - paramOr(0, 1));
		m_wrapPending = false;
		break;
	case 'E':
		m_cursorRow = qMin(m_rows - 1, m_cursorRow + paramOr(0, 1));
		m_cursorCol = 0;
		m_wrapPending = false;
		break;
	case 'F':
		m_cursorRow = qMax(0, m_cursorRow - paramOr(0, 1));
		m_cursorCol = 0;
		m_wrapPending = false;
		break;
	case 'G':
	case '`':
		m_cursorCol = qBound(0, paramOr(0, 1) - 1, cols - 1);
		m_wrapPending = false;
		break;
	case 'H':
	case 'f': {
		int row = paramOr(0, 1) - 1 + (m_originMode ? m_scrollTop : 0);
		const int col = paramOr(1, 1) - 1;
		if (m_originMode)
			row = qBound(m_scrollTop, row, m_scrollBottom);
		else
			row = qBound(0, row, m_rows - 1);
		m_cursorRow = row;
		m_cursorCol = qBound(0, col, cols - 1);
		m_wrapPending = false;
		break;
	}
	case 'I': tabForward(paramOr(0, 1)); break;
	case 'Z': tabBackward(paramOr(0, 1)); break;
	case 'J': {
		const int mode = paramAt(0, 0);
		if (mode == 0) {
			eraseRange(m_cursorRow, m_cursorCol, cols);
			for (int r = m_cursorRow + 1; r < m_rows; ++r) eraseRange(r, 0, cols);
		} else if (mode == 1) {
			for (int r = 0; r < m_cursorRow; ++r) eraseRange(r, 0, cols);
			eraseRange(m_cursorRow, 0, m_cursorCol + 1);
		} else if (mode == 2 || mode == 3) {
			for (int r = 0; r < m_rows; ++r) eraseRange(r, 0, cols);
			if (mode == 3 && !priv && !m_altScreenActive) m_history.clear();
		}
		break;
	}
	case 'K': {
		const int mode = paramAt(0, 0);
		if (mode == 0)
			eraseRange(m_cursorRow, m_cursorCol, cols);
		else if (mode == 1)
			eraseRange(m_cursorRow, 0, m_cursorCol + 1);
		else if (mode == 2)
			eraseRange(m_cursorRow, 0, cols);
		break;
	}
	case 'X': {
		const int n = paramOr(0, 1);
		eraseRange(m_cursorRow, m_cursorCol, qMin(cols, m_cursorCol + n));
		break;
	}
	case 'L': {
		if (m_cursorRow >= m_scrollTop && m_cursorRow <= m_scrollBottom) {
			const int n = qMin(paramOr(0, 1), m_scrollBottom - m_cursorRow + 1);
			const int oldTop = m_scrollTop;
			m_scrollTop = m_cursorRow;
			scrollRegionDown(n);
			m_scrollTop = oldTop;
		}
		break;
	}
	case 'M': {
		if (m_cursorRow >= m_scrollTop && m_cursorRow <= m_scrollBottom) {
			const int n = qMin(paramOr(0, 1), m_scrollBottom - m_cursorRow + 1);
			const int oldTop = m_scrollTop;
			m_scrollTop = m_cursorRow;
			scrollRegionUp(n);
			m_scrollTop = oldTop;
		}
		break;
	}
	case 'P': deleteCells(paramOr(0, 1)); break;
	case 'S': scrollRegionUp(paramOr(0, 1)); break;
	case 'T': scrollRegionDown(paramOr(0, 1)); break;
	case 'b': {
		const int n = qMin(paramOr(0, 1), 10000);
		for (int i = 0; i < n; ++i) putChar(m_lastChar);
		break;
	}
	case 'c':
		if (m_privatePrefix == '>')
			emit response(QByteArrayLiteral("\x1b[>0;10;1c"));
		else
			emit response(QByteArrayLiteral("\x1b[?1;2c"));
		break;
	case 'd': {
		int row = paramOr(0, 1) - 1 + (m_originMode ? m_scrollTop : 0);
		if (m_originMode)
			m_cursorRow = qBound(m_scrollTop, row, m_scrollBottom);
		else
			m_cursorRow = qBound(0, row, m_rows - 1);
		m_wrapPending = false;
		break;
	}
	case 'g': {
		const int mode = paramAt(0, 0);
		if (mode == 0) {
			if (m_cursorCol >= 0 && m_cursorCol < m_tabStops.size()) m_tabStops[m_cursorCol] = false;
		} else if (mode == 3) {
			m_tabStops.fill(false);
		}
		break;
	}
	case 'h':
		if (priv)
			handleDecMode(true);
		else if (m_privatePrefix == 0)
			handleAnsiMode(true);
		break;
	case 'l':
		if (priv)
			handleDecMode(false);
		else if (m_privatePrefix == 0)
			handleAnsiMode(false);
		break;
	case 'm':
		handleSgr();
		break;
	case 'n': {
		const int mode = paramAt(0, 0);
		if (priv) {
			if (mode == 6) {
				reportCursorPosition();
			} else if (mode == 15) {
				emit response(QByteArrayLiteral("\x1b[?13n"));
			}
		} else if (mode == 5) {
			emit response(QByteArrayLiteral("\x1b[0n"));
		} else if (mode == 6) {
			const int row = m_cursorRow + 1;
			const int col = m_cursorCol + 1;
			emit response(QByteArray("\x1b[") + QByteArray::number(row) + ';' +
			              QByteArray::number(col) + 'R');
		}
		break;
	}
	case 'r': {
		if (m_privatePrefix != 0) break;
		int top = paramOr(0, 1) - 1;
		int bottom = paramOr(1, m_rows) - 1;
		top = qBound(0, top, m_rows - 1);
		bottom = qBound(0, bottom, m_rows - 1);
		if (top < bottom) {
			m_scrollTop = top;
			m_scrollBottom = bottom;
			goHome();
		}
		break;
	}
	case 's':
		if (!priv) saveCursor();
		break;
	case 'u':
		if (!priv) restoreCursor();
		break;
	case 't': {
		const int mode = paramAt(0, 0);
		if (mode == 18) {
			emit response(QByteArray("\x1b[8;") + QByteArray::number(m_rows) + ';' +
			              QByteArray::number(cols) + 't');
		}
		break;
	}
	default:
		break;
	}
}

void TerminalEmulator::reportCursorPosition() {
	int row = m_cursorRow + 1;
	if (m_originMode) row = m_cursorRow - m_scrollTop + 1;
	const int col = m_cursorCol + 1;
	emit response(QByteArray("\x1b[?") + QByteArray::number(row) + ';' +
	              QByteArray::number(col) + 'R');
}

void TerminalEmulator::handleSgr() {
	if (m_paramCount == 0) {
		m_fg = DefaultColor;
		m_bg = DefaultColor;
		m_flags = 0;
		return;
	}
	for (int i = 0; i < m_paramCount; ++i) {
		const int p = m_params[i];
		switch (p) {
		case 0:
			m_fg = DefaultColor;
			m_bg = DefaultColor;
			m_flags = 0;
			break;
		case 1: m_flags |= FlagBold; break;
		case 2: m_flags |= FlagDim; break;
		case 3: m_flags |= FlagItalic; break;
		case 4: m_flags |= FlagUnderline; break;
		case 5:
		case 6: m_flags |= FlagBlink; break;
		case 7: m_flags |= FlagInverse; break;
		case 8: m_flags |= FlagHidden; break;
		case 9: m_flags |= FlagStrike; break;
		case 21: m_flags |= FlagUnderline; break;
		case 22: m_flags &= static_cast<quint8>(~(FlagBold | FlagDim)); break;
		case 23: m_flags &= static_cast<quint8>(~FlagItalic); break;
		case 24: m_flags &= static_cast<quint8>(~FlagUnderline); break;
		case 25: m_flags &= static_cast<quint8>(~FlagBlink); break;
		case 27: m_flags &= static_cast<quint8>(~FlagInverse); break;
		case 28: m_flags &= static_cast<quint8>(~FlagHidden); break;
		case 29: m_flags &= static_cast<quint8>(~FlagStrike); break;
		case 39: m_fg = DefaultColor; break;
		case 49: m_bg = DefaultColor; break;
		default:
			if (p >= 30 && p <= 37) {
				m_fg = indexedColor(static_cast<quint8>(p - 30));
			} else if (p >= 40 && p <= 47) {
				m_bg = indexedColor(static_cast<quint8>(p - 40));
			} else if (p >= 90 && p <= 97) {
				m_fg = indexedColor(static_cast<quint8>(8 + p - 90));
			} else if (p >= 100 && p <= 107) {
				m_bg = indexedColor(static_cast<quint8>(8 + p - 100));
			} else if (p == 38 || p == 48) {
				if (i + 1 >= m_paramCount) break;
				const int kind = m_params[i + 1];
				if (kind == 5 && i + 2 < m_paramCount) {
					const quint8 idx = static_cast<quint8>(qBound(0, m_params[i + 2], 255));
					if (p == 38)
						m_fg = indexedColor(idx);
					else
						m_bg = indexedColor(idx);
					i += 2;
				} else if (kind == 2 && i + 4 < m_paramCount) {
					const quint8 r = static_cast<quint8>(qBound(0, m_params[i + 2], 255));
					const quint8 g = static_cast<quint8>(qBound(0, m_params[i + 3], 255));
					const quint8 b = static_cast<quint8>(qBound(0, m_params[i + 4], 255));
					if (p == 38)
						m_fg = rgbColor(r, g, b);
					else
						m_bg = rgbColor(r, g, b);
					i += 4;
				} else {
					i += 1;
				}
			}
			break;
		}
	}
}

void TerminalEmulator::handleDecMode(bool set) {
	for (int i = 0; i < m_paramCount; ++i) handleDecPrivateMode(m_params[i], set);
}

void TerminalEmulator::handleDecPrivateMode(int mode, bool set) {
	switch (mode) {
	case 1: m_appCursor = set; break;
	case 5: m_reverseVideo = set; break;
	case 6:
		m_originMode = set;
		goHome();
		break;
	case 7: m_autoWrap = set; break;
	case 25: m_cursorVisible = set; break;
	case 47:
	case 1047:
		if (set)
			enterAltScreen(false);
		else
			leaveAltScreen();
		break;
	case 1048:
		if (set)
			saveCursor();
		else
			restoreCursor();
		break;
	case 1049:
		if (set) {
			saveCursor();
			enterAltScreen(true);
		} else {
			leaveAltScreen();
			restoreCursor();
		}
		break;
	case 1000:
		if (set)
			m_mouseMode = 1000;
		else if (m_mouseMode == 1000)
			m_mouseMode = 0;
		break;
	case 1002:
		if (set)
			m_mouseMode = 1002;
		else if (m_mouseMode == 1002)
			m_mouseMode = 0;
		break;
	case 1003:
		if (set)
			m_mouseMode = 1003;
		else if (m_mouseMode == 1003)
			m_mouseMode = 0;
		break;
	case 1004: m_focusReporting = set; break;
	case 1006: m_mouseSgr = set; break;
	case 2004: m_bracketedPaste = set; break;
	default: break;
	}
}

void TerminalEmulator::handleAnsiMode(bool set) {
	for (int i = 0; i < m_paramCount; ++i) {
		if (m_params[i] == 4) m_insertMode = set;
	}
}

// ---------------------------------------------------------------------------
// Printing and editing
// ---------------------------------------------------------------------------

void TerminalEmulator::writeCell(int row, int col, const Cell &cell) {
	Row &r = activeRow(row);
	if (col >= 0 && col < r.size()) r[col] = cell;
}

void TerminalEmulator::clearCellForOverwrite(int row, int col) {
	Row &r = activeRow(row);
	if (col < 0 || col >= r.size()) return;
	if (r[col].width == 0 && col > 0 && r[col - 1].width == 2) r[col - 1] = Cell();
	if (r[col].width == 2 && col + 1 < r.size() && r[col + 1].width == 0) r[col + 1] = Cell();
}

void TerminalEmulator::putChar(char32_t cp) {
	int w = charWidth(cp);
	if (w <= 0) return; // combining marks are not composed in this emulator
	const int cols = columns();
	if (m_wrapPending) {
		if (m_autoWrap) {
			m_cursorCol = 0;
			indexDown();
		}
		m_wrapPending = false;
	}
	if (w == 2 && m_cursorCol >= cols - 1) {
		if (m_autoWrap) {
			m_cursorCol = 0;
			indexDown();
		} else {
			m_cursorCol = qMax(0, cols - 2);
		}
	}
	if (m_cursorCol + w > cols) w = qMax(1, cols - m_cursorCol);
	if (m_insertMode) insertCells(w);
	const int row = m_cursorRow;
	const int col = m_cursorCol;
	clearCellForOverwrite(row, col);
	if (w == 2) clearCellForOverwrite(row, col + 1);
	Cell cell;
	cell.ch = cp;
	cell.fg = m_fg;
	cell.bg = m_bg;
	cell.flags = m_flags;
	cell.width = static_cast<quint8>(w);
	writeCell(row, col, cell);
	if (w == 2) {
		Cell cont = cell;
		cont.ch = U' ';
		cont.width = 0;
		writeCell(row, col + 1, cont);
	}
	m_lastChar = cp;
	m_lastCharWidth = w;
	m_cursorCol = col + w;
	if (m_cursorCol >= cols) {
		m_cursorCol = cols - 1;
		m_wrapPending = m_autoWrap;
	}
}

void TerminalEmulator::eraseRange(int row, int start, int end) {
	if (row < 0 || row >= m_rows) return;
	Row &r = activeRow(row);
	const int cols = r.size();
	start = qBound(0, start, cols);
	end = qBound(0, end, cols);
	if (start >= end) return;
	// Blank a wide leader whose continuation is the first cell in the range.
	if (start > 0 && r[start].width == 0 && r[start - 1].width == 2) r[start - 1] = eraseCell();
	// Blank a continuation whose leader is the last cell in the range.
	if (end < cols && r[end].width == 0 && r[end - 1].width == 2) r[end] = eraseCell();
	const Cell blank = eraseCell();
	for (int c = start; c < end; ++c) r[c] = blank;
}

void TerminalEmulator::eraseLineRange(int row, int start, int end) {
	eraseRange(row, start, end);
}

void TerminalEmulator::insertCells(int count) {
	if (count <= 0 || m_cursorRow < 0 || m_cursorRow >= m_rows) return;
	const int cols = columns();
	if (m_cursorCol >= cols) return;
	count = qMin(count, cols - m_cursorCol);
	Row &r = activeRow(m_cursorRow);
	// Insertion splits a wide character: drop it.
	if (m_cursorCol > 0 && r[m_cursorCol].width == 0 && r[m_cursorCol - 1].width == 2) {
		r[m_cursorCol - 1] = Cell();
		r[m_cursorCol] = Cell();
	}
	for (int c = cols - 1; c >= m_cursorCol + count; --c) r[c] = r[c - count];
	for (int c = m_cursorCol; c < m_cursorCol + count; ++c) r[c] = Cell();
	fixRowWide(r);
}

void TerminalEmulator::deleteCells(int count) {
	if (count <= 0 || m_cursorRow < 0 || m_cursorRow >= m_rows) return;
	const int cols = columns();
	if (m_cursorCol >= cols) return;
	count = qMin(count, cols - m_cursorCol);
	Row &r = activeRow(m_cursorRow);
	if (m_cursorCol > 0 && r[m_cursorCol].width == 0 && r[m_cursorCol - 1].width == 2) {
		r[m_cursorCol - 1] = Cell();
	}
	for (int c = m_cursorCol; c < cols - count; ++c) r[c] = r[c + count];
	for (int c = cols - count; c < cols; ++c) r[c] = Cell();
	fixRowWide(r);
}

void TerminalEmulator::eraseChars(int count) {
	if (count <= 0) return;
	eraseRange(m_cursorRow, m_cursorCol, m_cursorCol + count);
}

// ---------------------------------------------------------------------------
// Scrolling and movement
// ---------------------------------------------------------------------------

void TerminalEmulator::indexDown() {
	m_wrapPending = false;
	if (m_cursorRow == m_scrollBottom)
		scrollRegionUp(1);
	else if (m_cursorRow < m_rows - 1)
		++m_cursorRow;
}

void TerminalEmulator::reverseIndexUp() {
	m_wrapPending = false;
	if (m_cursorRow == m_scrollTop)
		scrollRegionDown(1);
	else if (m_cursorRow > 0)
		--m_cursorRow;
}

void TerminalEmulator::tabForward(int count) {
	if (count <= 0) return;
	const int cols = columns();
	if (cols <= 0) return;
	for (int i = 0; i < count; ++i) {
		int c = m_cursorCol + 1;
		while (c < cols && !(c < m_tabStops.size() && m_tabStops[c])) ++c;
		m_cursorCol = qMin(c, cols - 1);
	}
	m_wrapPending = false;
}

void TerminalEmulator::tabBackward(int count) {
	if (count <= 0) return;
	for (int i = 0; i < count; ++i) {
		int c = m_cursorCol - 1;
		while (c > 0 && !(c < m_tabStops.size() && m_tabStops[c])) --c;
		m_cursorCol = qMax(0, c);
	}
	m_wrapPending = false;
}

void TerminalEmulator::scrollRegionUp(int count) {
	if (count <= 0) return;
	const int top = m_scrollTop;
	const int bottom = m_scrollBottom;
	if (top < 0 || bottom >= m_rows || top > bottom) return;
	const int regionHeight = bottom - top + 1;
	if (count > regionHeight) count = regionHeight;
	QVector<Row> &scr = m_altScreenActive ? m_altScreen : m_mainScreen;
	const bool fullScreen = (top == 0 && bottom == m_rows - 1);
	if (!m_altScreenActive && fullScreen) {
		for (int i = 0; i < count; ++i) pushHistory(std::move(scr[top + i]));
	} else {
		// Lines scrolled off a partial region or the alternate screen are discarded.
		for (int i = 0; i < count; ++i) scr[top + i].clear();
	}
	for (int r = top; r <= bottom - count; ++r) scr[r] = std::move(scr[r + count]);
	for (int r = bottom - count + 1; r <= bottom; ++r) scr[r] = Row(columns());
}

void TerminalEmulator::scrollRegionDown(int count) {
	if (count <= 0) return;
	const int top = m_scrollTop;
	const int bottom = m_scrollBottom;
	if (top < 0 || bottom >= m_rows || top > bottom) return;
	const int regionHeight = bottom - top + 1;
	if (count > regionHeight) count = regionHeight;
	QVector<Row> &scr = m_altScreenActive ? m_altScreen : m_mainScreen;
	for (int r = bottom; r >= top + count; --r) scr[r] = std::move(scr[r - count]);
	for (int r = top; r < top + count; ++r) scr[r] = Row(columns());
}

void TerminalEmulator::enterAltScreen(bool clear) {
	if (!m_altScreenActive) {
		SavedCursor cur;
		cur.row = m_cursorRow;
		cur.col = m_cursorCol;
		cur.wrapPending = m_wrapPending;
		cur.fg = m_fg;
		cur.bg = m_bg;
		cur.flags = m_flags;
		cur.charsetG0 = m_charsetG0;
		cur.charsetG1 = m_charsetG1;
		cur.gl = m_gl;
		cur.originMode = m_originMode;
		cur.autoWrap = m_autoWrap;
		m_mainCursorBeforeAlt = cur;
		m_altScreenActive = true;
	}
	if (clear || m_altScreen.size() != m_rows)
		m_altScreen.fill(Row(columns()), m_rows);
	for (Row &row : m_altScreen) {
		if (row.size() != columns()) row.resize(columns());
	}
	m_scrollTop = 0;
	m_scrollBottom = m_rows - 1;
	m_wrapPending = false;
	clampCursor();
}

void TerminalEmulator::leaveAltScreen() {
	if (!m_altScreenActive) return;
	m_altScreenActive = false;
	m_altScreen.fill(Row(columns()), m_rows);
	m_scrollTop = 0;
	m_scrollBottom = m_rows - 1;
	m_wrapPending = false;
	clampCursor();
}
