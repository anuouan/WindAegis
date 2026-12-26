#include "Localization.h"

#include <QApplication>
#include <QTranslator>

namespace {

struct TranslationEntry {
	const char *source;
	const char *zh;
};

const TranslationEntry kZhTranslations[] = {
	// Application window, sidebar, menus and common actions.
	{ "WindTerm Terminal", "WindTerm 终端" },
	{ "WindTerm Terminal (Qt %1, libssh %2)", "WindTerm 终端 (Qt %1, libssh %2)" },
	{ "Connections", "连接" },
	{ "Connect", "连接" },
	{ "Connect to the selected profile (or double-click it)", "连接到所选配置（或双击列表项）" },
	{ "New…", "新建…" },
	{ "Create a new connection profile", "创建新的连接配置" },
	{ "Edit…", "编辑…" },
	{ "Delete", "删除" },
	{ "Ready", "就绪" },
	{ "Connect to a local shell, an SSH host, a Telnet service or a raw TCP endpoint.",
	  "连接到本地 Shell、SSH 主机、Telnet 服务或原始 TCP 端点。" },
	{ "New Connection…", "新建连接…" },
	{ "Start Local Shell", "启动本地 Shell" },
	{ "Double-click a saved connection in the sidebar to open it.\nPasswords and passphrases are kept in memory for the session and are never written to disk.",
	  "双击侧栏中已保存的连接以打开它。\n密码和私钥口令仅在本次会话期间保存在内存中，绝不会写入磁盘。" },
	{ "New Local Shell", "新建本地 Shell" },
	{ "Quit", "退出" },
	{ "Copy", "复制" },
	{ "Paste", "粘贴" },
	{ "Select All", "全选" },
	{ "Find…", "查找…" },
	{ "Clear Scrollback", "清除回滚缓冲区" },
	{ "Reset Terminal", "重置终端" },
	{ "Zoom In", "放大" },
	{ "Zoom Out", "缩小" },
	{ "Reset Zoom", "重置缩放" },
	{ "Show Sidebar", "显示侧栏" },
	{ "Dark Theme", "深色主题" },
	{ "Reconnect", "重新连接" },
	{ "Disconnect", "断开连接" },
	{ "Close Tab", "关闭标签页" },
	{ "Telnet Inspector", "Telnet 检查器" },
	{ "Crypto && Utilities", "加密 && 实用工具" },
	{ "Crypto & Utilities", "加密 & 实用工具" },
	{ "Widgets Showcase", "控件展示" },
	{ "SFTP Transfer…", "SFTP 传输…" },
	{ "About", "关于" },
	{ "&File", "文件" },
	{ "&Edit", "编辑" },
	{ "&View", "视图" },
	{ "&Session", "会话" },
	{ "&Tools", "工具" },
	{ "&Help", "帮助" },
	{ "Main", "主工具栏" },
	{ "Ln %1, Col %2", "行 %1, 列 %2" },

	// Connection dialogs and credential prompts.
	{ "Connection", "连接" },
	{ "New Connection", "新建连接" },
	{ "Edit Connection", "编辑连接" },
	{ "Name", "名称" },
	{ "Host", "主机" },
	{ "Port", "端口" },
	{ "Username", "用户名" },
	{ "Authentication", "认证方式" },
	{ "Password", "密码" },
	{ "Private key", "私钥" },
	{ "Passphrase", "私钥口令" },
	{ "Command", "命令" },
	{ "Arguments", "参数" },
	{ "Working dir", "工作目录" },
	{ "Name shown in the connection list", "连接列表中显示的名称" },
	{ "hostname or IP address", "主机名或 IP 地址" },
	{ "login name", "登录用户名" },
	{ "asked when connecting (never saved)", "连接时询问（永不保存）" },
	{ "OpenSSH or PEM private key file", "OpenSSH 或 PEM 私钥文件" },
	{ "Browse…", "浏览…" },
	{ "optional; asked when connecting", "可选；连接时询问" },
	{ "optional; defaults to the user profile", "可选；默认为用户配置目录" },
	{ "Passwords and passphrases are kept in memory for this session only and are never written to disk.",
	  "密码和私钥口令仅在本次会话期间保存在内存中，绝不会写入磁盘。" },
	{ "Connect after saving", "保存后连接" },
	{ "Save", "保存" },
	{ "Select Private Key", "选择私钥" },
	{ "All files (*)", "所有文件 (*)" },
	{ "Select Working Directory", "选择工作目录" },
	{ "Please enter a name for this connection.", "请输入此连接的名称。" },
	{ "Please enter the host to connect to.", "请输入要连接的主机。" },
	{ "Please enter a valid port.", "请输入有效的端口。" },
	{ "Please enter the SSH username.", "请输入 SSH 用户名。" },
	{ "Please select a private key file.", "请选择私钥文件。" },
	{ "Private key file does not exist:\n%1", "私钥文件不存在:\n%1" },
	{ "Please enter a command to run.", "请输入要运行的命令。" },
	{ "Delete Connection", "删除连接" },
	{ "Delete the connection \"%1\"?\nOpen terminal tabs are not affected.",
	  "删除连接 \"%1\"?\n已打开的终端标签页不受影响。" },
	{ "SSH Username", "SSH 用户名" },
	{ "Username for %1:%2:", "%1:%2 的用户名:" },
	{ "SSH Password", "SSH 密码" },
	{ "Password for %1@%2:%3:", "%1@%2:%3 的密码:" },
	{ "Private Key Passphrase", "私钥口令" },
	{ "Passphrase for %1@%2:%3 (leave empty if the key is not encrypted):",
	  "%1@%2:%3 的私钥口令（若私钥未加密请留空）:" },

	// Connection profile display text.
	{ "Local Shell", "本地 Shell" },
	{ "Raw TCP", "原始 TCP" },
	{ "(no host)", "(无主机)" },

	// Connection store errors.
	{ "Cannot open %1: %2", "无法打开 %1: %2" },
	{ "Invalid connection file %1: %2", "连接文件无效 %1: %2" },
	{ "Cannot create directory %1", "无法创建目录 %1" },
	{ "Cannot write %1: %2", "无法写入 %1: %2" },
	{ "Cannot save %1: %2", "无法保存 %1: %2" },

	// Host key verification.
	{ "Unknown Host Key", "未知主机密钥" },
	{ "The authenticity of host '%1' can't be established.", "无法确认主机 '%1' 的真实性。" },
	{ "%1 key fingerprint is:\n%2", "%1 密钥指纹为:\n%2" },
	{ "Accept && Remember", "接受并记住" },
	{ "Accept Once", "仅接受一次" },
	{ "Reject", "拒绝" },
	{ "Host Key Changed", "主机密钥已更改" },
	{ "WARNING: The host key for '%1' has changed!", "警告: 主机 '%1' 的主机密钥已更改!" },
	{ "Someone could be eavesdropping on you right now (man-in-the-middle attack).\nThe %1 key fingerprint is:\n%2\n\nChoose \"Connect Anyway\" only if you know the host was reinstalled or its key rotated.",
	  "现在可能有人正在窃听你（中间人攻击）。\n%1 密钥指纹为:\n%2\n\n仅当你确认主机已重装或密钥已轮换时，才选择 \"仍然连接\"。" },
	{ "Connect Anyway", "仍然连接" },
	{ "Cancel", "取消" },
	{ "Host Key Verification Failed", "主机密钥验证失败" },
	{ "The host key for '%1' could not be verified.", "无法验证主机 '%1' 的主机密钥。" },

	// SFTP transfer panel.
	{ "SFTP Transfer", "SFTP 传输" },
	{ "SFTP transfer requires an SSH connection profile.", "SFTP 传输需要 SSH 连接配置。" },
	{ "A transfer is already in progress.", "已有传输正在进行。" },
	{ "Upload local file", "上传本地文件" },
	{ "Download remote file", "下载远程文件" },
	{ "Direction:", "方向:" },
	{ "Select file to upload", "选择要上传的文件" },
	{ "Remote path:", "远程路径:" },
	{ "Save remote file", "保存远程文件" },
	{ "Resume if a partial file exists?", "若存在部分文件则续传?" },
	{ "Uploading…", "正在上传…" },
	{ "Downloading…", "正在下载…" },
	{ "%1 of %2 (%3%)", "%1 / %2 (%3%)" },
	{ "%1 of %2", "%1 / %2" },
	{ " — %1/s", " — %1/s" },
	{ "Transfer complete.", "传输完成。" },
	{ "Transfer cancelled after %1.", "传输在 %1 后已取消。" },
	{ "Transfer failed.", "传输失败。" },
	{ "Transfer complete", "传输完成" },
	{ "Transfer failed", "传输失败" },

	// Terminal tab and find bar.
	{ "Find in terminal", "在终端中查找" },
	{ "Match case", "区分大小写" },
	{ "Prev", "上一个" },
	{ "Previous match (Shift+Enter)", "上一个匹配 (Shift+Enter)" },
	{ "Next", "下一个" },
	{ "Next match (Enter)", "下一个匹配 (Enter)" },
	{ "Close", "关闭" },
	{ "Close find bar (Esc)", "关闭查找栏 (Esc)" },
	{ "Not connected", "未连接" },
	{ "Connecting…", "正在连接…" },
	{ "Connected", "已连接" },
	{ "Disconnecting…", "正在断开…" },
	{ "Disconnected", "已断开" },
	{ "Failed", "失败" },
	{ " (connecting…)", " (正在连接…)" },
	{ " (failed)", " (已失败)" },
	{ "No results", "无结果" },
	{ "Bell", "响铃" },
	{ "Server", "服务器" },

	// Diagnostic pages.
	{ "Component diagnostic page (not a terminal session)", "组件诊断页（非终端会话）" },
	{ "Telnet command code:", "Telnet 命令码:" },
	{ "Telnet option code:", "Telnet 选项码:" },
	{ "Default TelnetProtocol option vector:", "默认 TelnetProtocol 选项向量:" },
	{ "[%1] (unused)", "[%1] (未使用)" },
	{ "client", "客户端" },
	{ "server", "服务端" },
	{ "inactive", "未启用" },
	{ "active", "已启用" },
	{ "inactive, requested", "未启用，已请求" },
	{ "active, requested", "已启用，已请求" },
	{ "unknown", "未知" },
	{ "Cryptographic: PBKDF2 (HMAC-SHA3-512, 100000 rounds) + AES-256-CBC",
	  "加解密: PBKDF2 (HMAC-SHA3-512, 100000 轮) + AES-256-CBC" },
	{ "Run encrypt/decrypt round-trip", "运行加密/解密往返" },
	{ "Password:", "密码:" },
	{ "Onigmo regular expressions", "Onigmo 正则表达式" },
	{ "Run regex demo", "运行正则示例" },
	{ "Pattern: ([A-Za-z_]+)-([0-9]+)  on  \"release-windterm-2026 build-42\"",
	  "模式: ([A-Za-z_]+)-([0-9]+) 作用于 \"release-windterm-2026 build-42\"" },
	{ "Utility components: CircularBuffer, MemoryPointer, ScopeGuard, ThreadLocal",
	  "实用工具组件: CircularBuffer, MemoryPointer, ScopeGuard, ThreadLocal" },
	{ "Run utility checks", "运行工具检查" },
	{ "Exercises the WindTerm utility templates.", "运行 WindTerm 实用工具模板。" },
	{ "Splitter (hideIndex / showIndex):", "拆分器 (hideIndex / showIndex):" },
	{ "3 panes", "3 个面板" },
	{ "Middle pane toggleable", "中间面板可切换" },
	{ "Toggle middle pane", "切换中间面板" },
	{ "ScrollBar with 64-bit range 0 .. 10,000,000,000:", "64 位范围滚动条 0 .. 10,000,000,000:" },
	{ "value = %1 / %2", "值 = %1 / %2" },
	{ "Show PopupWidget", "显示 PopupWidget" },
	{ "This is a WindTerm PopupWidget.", "这是一个 WindTerm PopupWidget。" },
	{ "It is anchored to its parent button and\nfades in with a QGraphicsOpacityEffect.",
	  "它锚定在其父按钮上，\n并通过 QGraphicsOpacityEffect 淡入。" },
	{ "<h3>WindTerm Terminal Demo</h3><p>A terminal connection front-end built on the open-source WindTerm components.</p><p><b>Qt:</b> %1<br><b>libssh:</b> %2</p><p>Transports: Local shell (ConPTY), SSH (libssh/MbedTLS), Telnet (RFC 854), raw TCP.<br>Connection profiles: %3</p>",
	  "<h3>WindTerm 终端演示</h3><p>基于开源 WindTerm 组件构建的终端连接前端。</p><p><b>Qt:</b> %1<br><b>libssh:</b> %2</p><p>传输方式: 本地 Shell (ConPTY)、SSH (libssh/MbedTLS)、Telnet (RFC 854)、原始 TCP。<br>连接配置: %3</p>" },
	{ "About WindTerm Terminal", "关于 WindTerm 终端" },

	// Local session.
	{ "Local — %1", "本地 — %1" },
	{ "Local (%1)", "本地 (%1)" },
	{ "No local command configured.", "未配置本地命令。" },
	{ "ConPTY is not available (Windows 10 1809 or later is required).",
	  "ConPTY 不可用 (需要 Windows 10 1809 或更高版本)。" },
	{ "Starting %1…", "正在启动 %1…" },
	{ "Failed to start %1.", "启动 %1 失败。" },
	{ "Running %1 (ConPTY %2x%3)", "正在运行 %1 (ConPTY %2x%3)" },
	{ "Process exited", "进程已退出" },

	// Telnet session.
	{ "Connecting to %1:%2…", "正在连接 %1:%2…" },
	{ "Connected to %1:%2", "已连接到 %1:%2" },
	{ "Connection closed by remote host", "远程主机关闭了连接" },
	{ "Connection failed: %1", "连接失败: %1" },
	{ "Connection error: %1", "连接错误: %1" },
	{ "Connection to %1:%2 timed out.", "连接 %1:%2 超时。" },

	// SSH session.
	{ "Failed to initialize libssh.", "初始化 libssh 失败。" },
	{ "Reconnecting to %1:%2… (attempt %3)", "正在重新连接 %1:%2… (第 %3 次尝试)" },
	{ "Failed to allocate an SSH session.", "无法分配 SSH 会话。" },
	{ "Invalid SSH options: %1", "SSH 选项无效: %1" },
	{ "Connection cancelled.", "连接已取消。" },
	{ "Host key verified.", "主机密钥已验证。" },
	{ "Host key verification failed: %1", "主机密钥验证失败: %1" },
	{ "Host key was rejected.", "主机密钥已被拒绝。" },
	{ "Warning: could not save host key to known_hosts: %1",
	  "警告: 无法将主机密钥保存到 known_hosts: %1" },
	{ "Authenticating…", "正在认证…" },
	{ "Authentication failed: %1", "认证失败: %1" },
	{ "Failed to open SSH channel: %1", "打开 SSH 通道失败: %1" },
	{ "Failed to open SSH session: %1", "打开 SSH 会话失败: %1" },
	{ "Failed to request a PTY: %1", "请求 PTY 失败: %1" },
	{ "Failed to start a remote shell: %1", "启动远程 Shell 失败: %1" },
	{ "Connected to %1@%2:%3", "已连接到 %1@%2:%3" },
	{ "Connection lost: %1", "连接丢失: %1" },
	{ "Write failed: %1", "写入失败: %1" },
	{ "Read failed: %1", "读取失败: %1" },
	{ "Connection timed out (no response from server).", "连接超时 (服务器无响应)。" },
	{ "Connection lost during keepalive: %1", "保活期间连接丢失: %1" },
	{ "Connection lost.", "连接丢失。" },
	{ "Connection closed", "连接已关闭" },
	{ "Connection failed", "连接失败" },
	{ "Cannot create directory '%1' for known_hosts.", "无法创建 known_hosts 目录 '%1'。" },
	{ "No host configured.", "未配置主机。" },
	{ "Invalid port: 0 (expected 1-65535).", "端口无效: 0 (应为 1-65535)。" },
	{ "Invalid connect timeout: %1 seconds (expected 0 or greater).",
	  "连接超时无效: %1 秒 (应为 0 或更大)。" },

	// SFTP transfer worker.
	{ "Cancelling…", "正在取消…" },
	{ "Cancelled", "已取消" },
	{ "Opening SFTP session…", "正在打开 SFTP 会话…" },
	{ "Failed to start SFTP subsystem: %1", "启动 SFTP 子系统失败: %1" },
	{ "Failed to initialize SFTP session: %1 (SFTP error %2 %3)",
	  "初始化 SFTP 会话失败: %1 (SFTP 错误 %2 %3)" },
	{ "SFTP session ready", "SFTP 会话就绪" },
	{ "Failed to open local file '%1': %2", "无法打开本地文件 '%1': %2" },
	{ "Remote file already complete (%1 bytes).", "远程文件已完整 (%1 字节)。" },
	{ "Failed to open remote file '%1': %2 (SFTP error %3 %4)",
	  "无法打开远程文件 '%1': %2 (SFTP 错误 %3 %4)" },
	{ "Failed to seek remote file '%1' to %2: %3 (SFTP error %4 %5)",
	  "无法将远程文件 '%1' 定位到 %2: %3 (SFTP 错误 %4 %5)" },
	{ "Failed to seek local file '%1' to %2: %3", "无法将本地文件 '%1' 定位到 %2: %3" },
	{ "Remote file not found or not accessible: %1 (%2, SFTP error %3 %4)",
	  "远程文件不存在或无法访问: %1 (%2, SFTP 错误 %3 %4)" },
	{ "Local file already complete (%1 bytes).", "本地文件已完整 (%1 字节)。" },
	{ "Remote host closed the SFTP channel.", "远程主机关闭了 SFTP 通道。" },
	{ "SFTP channel read failed: %1", "SFTP 通道读取失败: %1" },
	{ "Uploaded %1 bytes.", "已上传 %1 字节。" },
	{ "Downloaded %1 bytes.", "已下载 %1 字节。" },
	{ "SFTP write failed: %1 (SFTP error %2 %3)", "SFTP 写入失败: %1 (SFTP 错误 %2 %3)" },
	{ "SFTP read failed: %1 (SFTP error %2 %3)", "SFTP 读取失败: %1 (SFTP 错误 %2 %3)" },
	{ "Remote file ended unexpectedly (%1 of %2 bytes).", "远程文件意外结束 (%1 / %2 字节)。" },
	{ "SFTP read returned no data without EOF.", "SFTP 读取在未到 EOF 时返回空数据。" },
	{ "Failed to write local file '%1': %2", "无法写入本地文件 '%1': %2" },
	{ "Failed to read local file '%1': %2", "无法读取本地文件 '%1': %2" },
	{ "Local file ended unexpectedly (%1 of %2 bytes read).", "本地文件意外结束 (已读取 %1 / %2 字节)。" },
	{ "SFTP write request failed: %1 (SFTP error %2 %3)",
	  "SFTP 写请求失败: %1 (SFTP 错误 %2 %3)" },
	{ "SFTP server capped write length unexpectedly.", "SFTP 服务器意外限制了写入长度。" },
	{ "SFTP read request failed: %1 (SFTP error %2 %3)", "SFTP 读请求失败: %1 (SFTP 错误 %2 %3)" },
	{ "SFTP transfer stalled (no progress and no channel window).",
	  "SFTP 传输停滞（无进展且通道窗口为零）。" },
	{ "SFTP transfer ended unexpectedly.", "SFTP 传输意外结束。" },
	{ "No local file path configured.", "未配置本地文件路径。" },
	{ "No remote path configured.", "未配置远程路径。" },

	// Qt standard buttons and chrome (the Qt install has no qtbase_zh_CN.qm).
	{ "OK", "确定" },
	{ "&OK", "确定(&O)" },
	{ "&Cancel", "取消(&C)" },
	{ "&Close", "关闭(&C)" },
	{ "&Save", "保存(&S)" },
	{ "&Yes", "是(&Y)" },
	{ "Yes", "是" },
	{ "&No", "否(&N)" },
	{ "No", "否" },
	{ "Yes to &All", "全部是(&A)" },
	{ "N&o to All", "全部否(&O)" },
	{ "Save All", "全部保存" },
	{ "Discard", "放弃" },
	{ "Apply", "应用" },
	{ "Reset", "重置" },
	{ "Abort", "终止" },
	{ "Retry", "重试" },
	{ "Ignore", "忽略" },
	{ "Restore Defaults", "恢复默认" },
	{ "Open", "打开" },
	{ "Choose", "选择" },
	{ "&Undo", "撤销(&U)" },
	{ "&Redo", "重做(&R)" },
	{ "Cu&t", "剪切(&T)" },
	{ "&Copy", "复制(&C)" },
	{ "&Paste", "粘贴(&P)" },
	{ "Look in:", "查找范围:" },
	{ "File name:", "文件名:" },
	{ "Files of type:", "文件类型:" },
	{ "Back", "后退" },
	{ "Parent Directory", "上级目录" },
	{ "Create New Folder", "新建文件夹" },
	{ "New Folder", "新建文件夹" },
	{ "List View", "列表视图" },
	{ "Detail View", "详细信息视图" },
	{ "Size", "大小" },
	{ "Type", "类型" },
	{ "Date Modified", "修改日期" },
	{ "Show hidden files", "显示隐藏文件" },
	{ "Sort", "排序" },
	{ "Ascending", "升序" },
	{ "Descending", "降序" },
	{ "Show Details", "显示详细信息" },
	{ "Hide Details", "隐藏详细信息" },
};

class EmbeddedZhTranslator : public QTranslator {
public:
	QString translate(const char *context, const char *sourceText, const char *disambiguation = nullptr,
					  int n = -1) const override {
		Q_UNUSED(context)
		Q_UNUSED(disambiguation)
		Q_UNUSED(n)
		if (!sourceText) {
			return QString();
		}
		const QString key = QString::fromUtf8(sourceText);
		for (const TranslationEntry &entry : kZhTranslations) {
			if (key == QString::fromUtf8(entry.source)) {
				return QString::fromUtf8(entry.zh);
			}
		}
		return QString();
	}

	bool isEmpty() const override { return false; }
};

EmbeddedZhTranslator &embeddedTranslator() {
	static EmbeddedZhTranslator translator;
	return translator;
}

} // namespace

bool LocalizationSupport::parse(const QString &text, Language *language) {
	const QString lowered = text.trimmed().toLower();
	const bool isZh = lowered == QLatin1String("zh") || lowered.startsWith(QLatin1String("zh-"))
		|| lowered.startsWith(QLatin1String("zh_")) || lowered == QLatin1String("chinese")
		|| lowered == QStringLiteral("中文") || lowered == QStringLiteral("简体中文");
	const bool isEn = lowered == QLatin1String("en") || lowered.startsWith(QLatin1String("en-"))
		|| lowered.startsWith(QLatin1String("en_")) || lowered == QLatin1String("english")
		|| lowered == QStringLiteral("英文");
	if (isZh) {
		if (language) {
			*language = Language::Zh;
		}
		return true;
	}
	if (isEn) {
		if (language) {
			*language = Language::En;
		}
		return true;
	}
	return false;
}

QString LocalizationSupport::name(Language language) {
	return language == Language::En ? QLatin1String("en") : QLatin1String("zh");
}

Language LocalizationSupport::defaultLanguage() {
	return Language::Zh;
}

void LocalizationSupport::apply(QApplication *app, Language language) {
	if (!app) {
		return;
	}
	app->removeTranslator(&embeddedTranslator());
	if (language == Language::Zh) {
		app->installTranslator(&embeddedTranslator());
	}
	app->setProperty("windtermLanguage", name(language));
}

Language LocalizationSupport::current(const QApplication *app) {
	if (!app) {
		return defaultLanguage();
	}
	Language language = defaultLanguage();
	parse(app->property("windtermLanguage").toString(), &language);
	return language;
}
