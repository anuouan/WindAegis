#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

#include <deque>

// A self-contained VT100/xterm-compatible terminal emulator.
//
// It owns a screen grid for the main and alternate screens, a scrollback
// history for the main screen, the cursor and SGR attributes, and an
// incremental escape-sequence parser.  It has no UI dependencies so that it
// can be unit tested headlessly.
class TerminalEmulator : public QObject {
	Q_OBJECT

public:
	struct Cell {
		char32_t ch = U' ';
		quint32 fg = 0xFFFFFFFFu;
		quint32 bg = 0xFFFFFFFFu;
		quint8 flags = 0;
		quint8 width = 1; // 1 = normal, 2 = wide leader, 0 = continuation of wide char
	};

	enum Flag : quint8 {
		FlagBold = 0x01,
		FlagDim = 0x02,
		FlagItalic = 0x04,
		FlagUnderline = 0x08,
		FlagBlink = 0x10,
		FlagInverse = 0x20,
		FlagHidden = 0x40,
		FlagStrike = 0x80,
	};

	// Color encoding: 0xFFFFFFFF = default, 0x80000000 | index, 0x40000000 | rgb.
	static constexpr quint32 DefaultColor = 0xFFFFFFFFu;

	static bool isDefaultColor(quint32 color) { return color == DefaultColor; }
	static bool isIndexedColor(quint32 color) { return (color & 0xC0000000u) == 0x80000000u; }
	static bool isRgbColor(quint32 color) { return (color & 0xC0000000u) == 0x40000000u; }
	static quint32 indexedColor(quint8 index) { return 0x80000000u | index; }
	static quint32 rgbColor(quint8 r, quint8 g, quint8 b) {
		return 0x40000000u | (static_cast<quint32>(r) << 16) | (static_cast<quint32>(g) << 8) | b;
	}
	static quint8 colorIndex(quint32 color) { return static_cast<quint8>(color & 0xFFu); }
	static void colorRgb(quint32 color, quint8 *r, quint8 *g, quint8 *b) {
		*r = static_cast<quint8>((color >> 16) & 0xFFu);
		*g = static_cast<quint8>((color >> 8) & 0xFFu);
		*b = static_cast<quint8>(color & 0xFFu);
	}

	explicit TerminalEmulator(int rows = 24, int columns = 80, QObject *parent = nullptr);

	int rows() const { return m_rows; }
	int columns() const { return m_rows > 0 ? m_mainScreen.at(0).size() : 0; }

	int historySize() const;
	int totalLines() const { return historySize() + rows(); }
	const QVector<Cell> &lineAt(int unifiedIndex) const;
	QString lineText(int unifiedIndex) const;
	QString screenText() const;
	QString fullText() const;

	int cursorRow() const { return m_cursorRow; }
	int cursorColumn() const { return m_cursorCol; }
	bool cursorVisible() const { return m_cursorVisible; }
	bool wrapPending() const { return m_wrapPending; }

	bool alternativeScreen() const { return m_altScreenActive; }
	bool applicationCursorKeys() const { return m_appCursor; }
	bool applicationKeypad() const { return m_appKeypad; }
	bool bracketedPaste() const { return m_bracketedPaste; }
	bool originMode() const { return m_originMode; }
	bool insertMode() const { return m_insertMode; }
	bool autoWrap() const { return m_autoWrap; }
	bool reverseVideo() const { return m_reverseVideo; }
	bool focusReporting() const { return m_focusReporting; }
	int mouseReportingMode() const { return m_mouseMode; } // 0 = off, 1000 / 1002 / 1003
	bool mouseSgrMode() const { return m_mouseSgr; }
	bool isMouseReporting() const { return m_mouseMode != 0; }
	QString title() const { return m_title; }
	quint64 revision() const { return m_revision; }

	int scrollbackLimit() const { return m_scrollbackLimit; }
	void setScrollbackLimit(int lines);

	void reset(bool hard = true);
	void clearScrollback();

	void feed(const QByteArray &data);
	void feed(const QString &text) { feed(text.toUtf8()); }
	void resize(int rows, int columns);

	static int charWidth(char32_t ch);

signals:
	void changed();
	void titleChanged(const QString &title);
	void bell();
	void response(const QByteArray &data);

private:
	using Row = QVector<Cell>;
	enum State {
		StateGround,
		StateEscape,
		StateEscapeIntermediate,
		StateCsiEntry,
		StateCsiParam,
		StateCsiIntermediate,
		StateCsiIgnore,
		StateOsc,
		StateOscEscape,
		StateStringIgnore,
		StateStringIgnoreEscape,
	};
	enum Charset { CharsetAscii, CharsetDecSpecial };

	struct SavedCursor {
		int row = 0;
		int col = 0;
		bool wrapPending = false;
		quint32 fg = DefaultColor;
		quint32 bg = DefaultColor;
		quint8 flags = 0;
		int charsetG0 = CharsetAscii;
		int charsetG1 = CharsetAscii;
		int gl = 0;
		bool originMode = false;
		bool autoWrap = true;
	};

	Row &activeRow(int row);
	const Row &activeRow(int row) const;
	Row &activeScreenRow(int screenRow);
	const Row &activeScreenRow(int screenRow) const;
	Row blankRow() const;
	Cell blankCell() const;
	Cell eraseCell() const;

	void resetModes();
	void fullReset();
	void softReset();
	void saveCursor();
	void restoreCursor();

	void processByte(unsigned char byte);
	void handleControl(unsigned char byte);
	void handlePrintable(char32_t codepoint, bool applyCharset);
	void handleCsiDispatch(unsigned char final);
	void handleOsc(const QByteArray &payload);
	void dispatchEsc(unsigned char final, const QByteArray &intermediates);
	void handleSgr();
	void handleDecMode(bool set);
	void handleAnsiMode(bool set);
	void handleDecPrivateMode(int mode, bool set);

	int paramAt(int index, int defaultValue = 0) const;
	int paramOr(int index, int defaultValue) const; // treats 0 as default
	void clearParams();

	void putChar(char32_t cp);
	void writeCell(int row, int col, const Cell &cell);
	void clearCellForOverwrite(int row, int col);
	void eraseRange(int row, int colStart, int colEnd); // [start, end)
	void eraseLineRange(int row, int colStart, int colEnd);
	void insertCells(int count);
	void deleteCells(int count);
	void eraseChars(int count);

	void indexDown();
	void reverseIndexUp();
	void tabForward(int count);
	void tabBackward(int count);
	void scrollRegionUp(int count);
	void scrollRegionDown(int count);
	void pushHistory(Row &&row);
	void enterAltScreen(bool clear);
	void leaveAltScreen();
	void goHome();
	void clampCursor();
	void reportCursorPosition();

	static QString textFromCodepoint(char32_t cp);
	static char32_t translateDecSpecial(char32_t cp);
	static void appendUtf8(QByteArray &out, char32_t cp);

	int m_rows = 24;
	QVector<Row> m_mainScreen;
	QVector<Row> m_altScreen;
	bool m_altScreenActive = false;
	std::deque<Row> m_history;
	int m_scrollbackLimit = 5000;
	SavedCursor m_savedCursor;
	SavedCursor m_mainCursorBeforeAlt;
	bool m_hasSavedAltReturn = false;

	int m_cursorRow = 0;
	int m_cursorCol = 0;
	bool m_wrapPending = false;

	quint32 m_fg = DefaultColor;
	quint32 m_bg = DefaultColor;
	quint8 m_flags = 0;
	char32_t m_lastChar = U' ';
	int m_lastCharWidth = 1;

	bool m_autoWrap = true;
	bool m_originMode = false;
	bool m_insertMode = false;
	bool m_appCursor = false;
	bool m_appKeypad = false;
	bool m_cursorVisible = true;
	bool m_bracketedPaste = false;
	bool m_reverseVideo = false;
	bool m_focusReporting = false;
	int m_mouseMode = 0;
	bool m_mouseSgr = false;

	int m_scrollTop = 0;
	int m_scrollBottom = 0;

	int m_charsetG0 = CharsetAscii;
	int m_charsetG1 = CharsetAscii;
	int m_charsetG2 = CharsetAscii;
	int m_charsetG3 = CharsetAscii;
	int m_gl = 0;
	int m_singleShift = -1; // -1 none, 2 = G2, 3 = G3

	QVector<bool> m_tabStops;
	QString m_title;
	quint64 m_revision = 0;

	// Parser state
	State m_state = StateGround;
	QByteArray m_intermediates;
	int m_params[16];
	int m_paramCount = 0;
	int m_currentParam = -1;
	bool m_paramOverflow = false;
	char m_privatePrefix = 0;
	QByteArray m_oscBuffer;
	bool m_oscEscaped = false;

	// UTF-8 decoder state
	quint32 m_utf8Codepoint = 0;
	int m_utf8Remaining = 0;
	int m_utf8Min = 0;
	bool m_utf8Invalid = false;
};
