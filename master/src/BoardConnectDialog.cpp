// SPDX-License-Identifier: GPL-2.0-or-later

#include <QFileDialog>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>
#include <QtConcurrent>

#include "BoardAdb.h"
#include "BoardConnectDialog.h"
#include "MapTheme.h"


namespace
{

QLabel* label(const QString& text, const char* kind = nullptr)
{
	auto widget = new QLabel(text);
	widget->setWordWrap(true);
	if (kind)
	{
		widget->setProperty("kind", QLatin1String(kind));
	}
	return widget;
}

QPushButton* button(const QString& text, const char* name, const char* kind)
{
	auto widget = new QPushButton(text);
	widget->setObjectName(QLatin1String(name));
	widget->setCursor(Qt::PointingHandCursor);
	widget->setAutoDefault(false);
	widget->setProperty("kind", QLatin1String(kind));
	return widget;
}

// цифры кода с тонкими пробелами: читаются издали, выделяются мышью целиком
QString spaced(const QString& digits)
{
	QString out;
	for (const auto ch : digits)
	{
		out += (out.isEmpty() ? QString() : QStringLiteral("\u2009")) + ch;
	}
	return out;
}

}


BoardConnectDialog::BoardConnectDialog(BoardLink& link, const QString& ip, QWidget* parent) :
	QDialog(parent),
	m_link(link),
	m_preselected(ip),
	m_pages(new QStackedWidget),
	m_list(new QListWidget),
	m_code(new QLineEdit),
	m_address(new QLineEdit),
	m_adbNote(label(QString(), "muted")),
	m_error(label(QString(), "error")),
	m_go(button(QStringLiteral("Подключить"), "connectGo", "primary")),
	m_cancel(button(QStringLiteral("Отмена"), "connectCancel", "cancel")),
	m_hostName(label(QString(), "heading")),
	m_hostAddress(label(QString(), "muted")),
	m_hostCode(label(QStringLiteral("— — —"), "code")),
	m_hostTimer(label(QString(), "muted")),
	m_hostNote(label(QString(), "muted")),
	m_hostProblem(label(QString(), "error")),
	m_hostRequest(label(QString(), "subheading")),
	m_hostSas(label(QString(), "codeSmall")),
	m_hostCodeBox(new QWidget),
	m_hostRequestBox(new QFrame),
	m_hostRenew(button(QStringLiteral("Новый код"), "hostRenew", "cancel")),
	m_hostPick(button(QStringLiteral("Выбрать CaspianScreen.exe…"), "hostPick", "primary"))
{
	setObjectName(QStringLiteral("textInputDialog"));
	const bool castOnly = BoardHost::castOnly();
	setWindowTitle(castOnly ? QStringLiteral("Подключить доску") : QStringLiteral("Подключить устройство"));
	setMinimumWidth(520);

	auto rows = new QVBoxLayout(this);
	rows->setContentsMargins(22, 20, 22, 18);
	rows->setSpacing(12);

	// шапка: оранжевая плитка, заголовок, пояснение, закрыть
	auto head = new QHBoxLayout;
	head->setSpacing(12);
	auto mark = new QLabel;
	mark->setPixmap(MapTheme::badge(MapTheme::Icon::Plus, MapTheme::PrimaryPressed, MapTheme::PrimaryLight));
	head->addWidget(mark, 0, Qt::AlignTop);
	auto titles = new QVBoxLayout;
	titles->setSpacing(2);
	titles->addWidget(label(windowTitle(), "heading"));
	titles->addWidget(label(castOnly ? QStringLiteral("Один раз на каждую доску: после этого на неё можно транслировать экран этого ПК.")
							 : QStringLiteral("Один раз на каждое устройство: после этого оно показывает экран этого ПК по Wi-Fi."), "muted"));
	head->addLayout(titles, 1);
	auto close = new QPushButton;
	close->setObjectName(QStringLiteral("connectClose"));
	close->setProperty("kind", QStringLiteral("link"));
	close->setCursor(Qt::PointingHandCursor);
	close->setToolTip(QStringLiteral("Закрыть"));
	close->setAccessibleName(close->toolTip());
	close->setIcon(MapTheme::icon(MapTheme::Icon::Close));
	close->setIconSize({16, 16});
	close->setAutoDefault(false);
	head->addWidget(close, 0, Qt::AlignTop);
	rows->addLayout(head);

	// четыре способа: код на этом ПК, код на доске, ADB по сети, ADB по USB
	auto segments = new QFrame;
	segments->setObjectName(QStringLiteral("boardSegments"));
	auto segmentRow = new QHBoxLayout(segments);
	segmentRow->setContentsMargins(4, 4, 4, 4);
	segmentRow->setSpacing(4);
	const struct { const char* name; const char* text; } modes[] = {
		{"connectModeHost", "Код на этом ПК"}, {"connectModeCode", "Код на доске"}, {"connectModeNet", "ADB по сети"}, {"connectModeUsb", "ADB по USB"}};
	for (int i = 0; i < 4; ++i)
	{
		m_modes[i] = new QPushButton(QString::fromUtf8(modes[i].text));
		m_modes[i]->setObjectName(QLatin1String(modes[i].name));
		m_modes[i]->setCheckable(true);
		m_modes[i]->setAutoDefault(false);
		m_modes[i]->setCursor(Qt::PointingHandCursor);
		segmentRow->addWidget(m_modes[i], 1);
		connect(m_modes[i], &QPushButton::clicked, this, [this, i]() { setMode(Mode(i)); });
	}
	rows->addWidget(segments);
	segments->setVisible(castOnly == false);	// в версии для показа один способ: код на этом ПК

	// код на этом ПК: имя и адрес ПК, код; доска вводит их в приложении. Всё делает CaspianScreen.exe
	auto hostPage = new QWidget;
	auto hostRows = new QVBoxLayout(hostPage);
	hostRows->setContentsMargins(0, 0, 0, 0);
	hostRows->setSpacing(8);
	m_hostName->setObjectName(QStringLiteral("hostName"));
	m_hostAddress->setObjectName(QStringLiteral("hostAddress"));
	m_hostAddress->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_hostName->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_hostCode->setObjectName(QStringLiteral("hostCode"));
	m_hostCode->setAlignment(Qt::AlignCenter);
	m_hostCode->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_hostTimer->setObjectName(QStringLiteral("hostTimer"));
	m_hostNote->setObjectName(QStringLiteral("hostNote"));
	m_hostNote->setText(QStringLiteral("На доске: CaspianScreen → «Добавить компьютер». Выберите этот ПК в списке по имени (или введите IP-адрес выше) "
									   "и введите код. Потом здесь нужно подтвердить привязку."));
	m_hostProblem->setObjectName(QStringLiteral("hostProblem"));
	m_hostProblem->hide();
	m_hostRenew->hide();
	m_hostPick->hide();
	m_hostRequest->setObjectName(QStringLiteral("hostRequest"));
	m_hostSas->setObjectName(QStringLiteral("hostSas"));
	m_hostSas->setAlignment(Qt::AlignCenter);

	m_hostCodeBox->setObjectName(QStringLiteral("hostCodeBox"));
	auto codeBoxRows = new QVBoxLayout(m_hostCodeBox);
	codeBoxRows->setContentsMargins(0, 0, 0, 0);
	codeBoxRows->setSpacing(4);
	codeBoxRows->addWidget(label(QStringLiteral("Код для доски"), "subheading"));
	codeBoxRows->addWidget(m_hostCode);
	auto timerRow = new QHBoxLayout;
	timerRow->addWidget(m_hostTimer, 1);
	timerRow->addWidget(m_hostRenew);
	codeBoxRows->addLayout(timerRow);

	m_hostRequestBox->setObjectName(QStringLiteral("hostRequestBox"));
	m_hostRequestBox->setProperty("kind", QStringLiteral("card"));
	auto requestRows = new QVBoxLayout(m_hostRequestBox);
	requestRows->setContentsMargins(14, 12, 14, 12);
	requestRows->setSpacing(6);
	requestRows->addWidget(m_hostRequest);
	requestRows->addWidget(label(QStringLiteral("Код сверки должен совпадать с тем, что на доске:"), "muted"));
	requestRows->addWidget(m_hostSas);
	auto decideRow = new QHBoxLayout;
	decideRow->addStretch();
	auto deny = button(QStringLiteral("Отклонить"), "hostDeny", "cancel");
	auto approve = button(QStringLiteral("Привязать"), "hostApprove", "primary");
	decideRow->addWidget(deny);
	decideRow->addWidget(approve);
	requestRows->addLayout(decideRow);
	m_hostRequestBox->hide();
	connect(deny, &QPushButton::clicked, &m_host, &BoardHost::deny);
	connect(approve, &QPushButton::clicked, &m_host, &BoardHost::approve);
	connect(m_hostRenew, &QPushButton::clicked, &m_host, &BoardHost::renew);
	connect(m_hostPick, &QPushButton::clicked, this, [this]() {
		const auto file = QFileDialog::getOpenFileName(this, QStringLiteral("CaspianScreen.exe"), QString(), QStringLiteral("CaspianScreen.exe (*.exe)"));
		if (file.isEmpty() == false)
		{
			BoardHost::setExePath(file);
			m_host.begin();
		}
	});
	connect(&m_host, &BoardHost::changed, this, &BoardConnectDialog::updateHost);
	connect(&m_host, &BoardHost::paired, this, [this](const QString& name) {
		succeed(QStringLiteral("Доска «%1» привязана. Теперь её можно выбрать на доске для показа экрана этого ПК.").arg(name));
	});

	hostRows->addWidget(label(QStringLiteral("Этот ПК в сети"), "subheading"));
	hostRows->addWidget(m_hostName);
	hostRows->addWidget(m_hostAddress);
	hostRows->addSpacing(6);
	hostRows->addWidget(m_hostCodeBox);
	hostRows->addWidget(m_hostRequestBox);
	hostRows->addWidget(m_hostNote);
	hostRows->addWidget(m_hostProblem);
	hostRows->addWidget(m_hostPick, 0, Qt::AlignLeft);
	hostRows->addStretch();

	// по коду: выбрать доску из списка и ввести код с её экрана
	auto codePage = new QWidget;
	auto codeRows = new QVBoxLayout(codePage);
	codeRows->setContentsMargins(0, 0, 0, 0);
	codeRows->setSpacing(8);
	m_list->setObjectName(QStringLiteral("connectList"));
	auto listFont = m_list->font();
	listFont.setPixelSize(15);
	m_list->setFont(listFont);
	m_list->setMinimumHeight(110);
	m_list->setMaximumHeight(170);
	m_code->setObjectName(QStringLiteral("connectCode"));
	m_code->setMaxLength(7);
	m_code->setPlaceholderText(QStringLiteral("000 000"));
	m_code->setAlignment(Qt::AlignCenter);
	auto codeFont = m_code->font();
	codeFont.setPixelSize(24);
	codeFont.setLetterSpacing(QFont::AbsoluteSpacing, 6);
	m_code->setFont(codeFont);
	m_code->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9 ]*")), m_code));
	m_code->setInputMethodHints(Qt::ImhDigitsOnly);
	auto codeLabel = label(QStringLiteral("Код с экрана устройства"), "subheading");
	codeLabel->setBuddy(m_code);
	codeRows->addWidget(label(QStringLiteral("Найдены в сети"), "subheading"));
	codeRows->addWidget(m_list);
	codeRows->addWidget(codeLabel);
	codeRows->addWidget(m_code);
	codeRows->addWidget(label(QStringLiteral("Для приложения с удалённым управлением: CaspianScreen → «Удалённое управление» → «Показать код». "
											  "Для показа экрана этого ПК выберите «Код на этом ПК»."), "muted"));

	// по сети: адрес устройства, настройка по ADB
	auto networkPage = new QWidget;
	auto networkRows = new QVBoxLayout(networkPage);
	networkRows->setContentsMargins(0, 0, 0, 0);
	networkRows->setSpacing(8);
	m_address->setObjectName(QStringLiteral("connectAddress"));
	m_address->setPlaceholderText(QStringLiteral("Например, 192.168.1.50"));
	auto addressLabel = label(QStringLiteral("IP-адрес устройства"), "subheading");
	addressLabel->setBuddy(m_address);
	m_adbNote->setObjectName(QStringLiteral("connectAdbNote"));
	m_adbNote->setText(BoardAdb::program().isEmpty()
					   ? QStringLiteral("adb.exe не найден. Положите adb.exe, AdbWinApi.dll и AdbWinUsbApi.dll из Android platform-tools "
										"рядом с veyon-master.exe.")
					   : QStringLiteral("Если на устройстве появится вопрос «Разрешить отладку?», отметьте «Всегда» и нажмите «Разрешить»."));
	networkRows->addWidget(addressLabel);
	networkRows->addWidget(m_address);
	networkRows->addWidget(label(QStringLiteral("На устройстве должна быть включена отладка по сети (порт 5555)."), "muted"));
	networkRows->addWidget(m_adbNote);
	networkRows->addStretch();

	// по USB: устройство одно, адрес не нужен
	auto usbPage = new QWidget;
	auto usbRows = new QVBoxLayout(usbPage);
	usbRows->setContentsMargins(0, 0, 0, 0);
	usbRows->setSpacing(8);
	usbRows->addWidget(label(QStringLiteral("Подключите устройство USB-кабелем к этому ПК. Оно должно быть единственным подключённым по USB, "
											"на нём включена отладка по USB."), "muted"));
	m_usbNote = label(QString(), "muted");
	m_usbNote->setObjectName(QStringLiteral("connectUsbNote"));
	m_usbNote->setText(BoardAdb::program().isEmpty()
					   ? QStringLiteral("adb.exe не найден. Положите adb.exe, AdbWinApi.dll и AdbWinUsbApi.dll из Android platform-tools "
										"рядом с veyon-master.exe.")
					   : QStringLiteral("Если на устройстве появится вопрос «Разрешить отладку?», отметьте «Всегда» и нажмите «Разрешить»."));
	usbRows->addWidget(m_usbNote);
	usbRows->addStretch();

	m_pages->addWidget(hostPage);
	m_pages->addWidget(codePage);
	m_pages->addWidget(networkPage);
	m_pages->addWidget(usbPage);
	rows->addWidget(m_pages);

	m_error->setObjectName(QStringLiteral("connectError"));
	m_error->hide();
	rows->addWidget(m_error);

	auto actions = new QHBoxLayout;
	actions->addStretch();
	const auto cancel = m_cancel;
	actions->addWidget(cancel);
	actions->addWidget(m_go);
	rows->addLayout(actions);
	m_go->setDefault(true);

	connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
	connect(close, &QPushButton::clicked, this, &QDialog::reject);
	connect(m_go, &QPushButton::clicked, this, &BoardConnectDialog::run);
	connect(m_code, &QLineEdit::returnPressed, this, &BoardConnectDialog::run);
	connect(m_address, &QLineEdit::returnPressed, this, &BoardConnectDialog::run);
	connect(&m_link, &BoardLink::changed, this, &BoardConnectDialog::fillList);

	fillList();
	setMode(HostMode);
}


void BoardConnectDialog::setMode(Mode mode)
{
	const auto before = m_mode;
	m_mode = mode;
	m_pages->setCurrentIndex(mode);
	for (int i = 0; i < 4; ++i)
	{
		m_modes[i]->setChecked(i == mode);
	}
	m_error->hide();
	// ADB без adb.exe не пойдёт; по коду он не нужен; в режиме «Код на этом ПК» кнопки подключения нет
	m_go->setVisible(mode != HostMode);
	m_cancel->setText(mode == HostMode ? QStringLiteral("Закрыть") : QStringLiteral("Отмена"));
	m_go->setEnabled(m_running == false && (mode == CodeMode || BoardAdb::program().isEmpty() == false));
	if (mode == HostMode)
	{
		if (before != HostMode || m_host.state().ready == false)
		{
			m_host.begin();
		}
		updateHost();
	}
	else if (before == HostMode)
	{
		m_host.end();
	}
	if (mode == CodeMode)
	{
		m_code->setFocus();
	}
	else if (mode == NetworkMode)
	{
		m_address->setFocus();
	}
}


void BoardConnectDialog::fillList()
{
	const auto chosen = m_list->count() ? selectedIp() : m_preselected;
	const auto boards = m_link.boards();
	m_list->clear();
	for (const auto& board : boards)
	{
		auto item = new QListWidgetItem(QStringLiteral("%1  ·  %2").arg(m_link.title(board), board.ip));
		item->setSizeHint({0, 34});
		item->setData(Qt::UserRole, board.ip);
		m_list->addItem(item);
		if (board.ip == chosen || boards.size() == 1)
		{
			m_list->setCurrentItem(item);
		}
	}
}


QString BoardConnectDialog::selectedIp() const
{
	const auto item = m_list->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}


void BoardConnectDialog::fail(const QString& text)
{
	m_running = false;
	m_go->setText(QStringLiteral("Подключить"));
	m_go->setEnabled(m_mode == CodeMode || BoardAdb::program().isEmpty() == false);
	m_error->setText(text);
	m_error->setVisible(text.isEmpty() == false);
}


void BoardConnectDialog::succeed(const QString& text)
{
	m_running = false;
	m_message = text;
	accept();
}


void BoardConnectDialog::run()
{
	if (m_running)
	{
		return;
	}
	m_error->hide();

	if (m_mode == CodeMode)
	{
		const auto ip = selectedIp();
		if (ip.isEmpty())
		{
			fail(QStringLiteral("Выберите устройство в списке выше."));
			return;
		}
		m_running = true;
		m_go->setEnabled(false);
		m_go->setText(QStringLiteral("Подключаю…"));
		QPointer<BoardConnectDialog> self(this);
		m_link.pair(ip, m_code->text(), [self](const QByteArray&, const QString& error) {
			if (self.isNull())
			{
				return;
			}
			if (error.isEmpty())
			{
				self->succeed(QStringLiteral("Устройство подключено. Картинка экрана появится через несколько секунд."));
			}
			else
			{
				self->fail(error);
			}
		});
		return;
	}

	const auto address = m_mode == UsbMode ? QString() : m_address->text().trimmed();
	if (m_mode == NetworkMode && BoardAdb::isAddress(address) == false)
	{
		fail(QStringLiteral("Введите IP-адрес в виде 192.168.1.50."));
		m_address->setFocus();
		return;
	}
	m_running = true;
	m_go->setEnabled(false);
	m_go->setText(QStringLiteral("Подключаю…"));
	auto watcher = new QFutureWatcher<QString>(this);
	connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher]() {
		const auto error = watcher->result();
		watcher->deleteLater();
		if (error.isEmpty())
		{
			succeed(m_mode == UsbMode ? QStringLiteral("Устройство настроено по USB. Оно появится в списке через несколько секунд, когда окажется в одной сети с этим ПК.")
									 : QStringLiteral("Устройство подключено. Оно появится в списке через несколько секунд."));
		}
		else
		{
			fail(error);
		}
	});
	const auto key = m_link.key();
	watcher->setFuture(QtConcurrent::run([address, key]() { return BoardAdb::setup(address, key); }));
}


void BoardConnectDialog::done(int result)
{
	m_host.end();
	QDialog::done(result);
}


void BoardConnectDialog::updateHost()
{
	const auto& state = m_host.state();
	const auto& problem = m_host.problem();
	m_hostProblem->setText(problem);
	m_hostProblem->setVisible(problem.isEmpty() == false);
	m_hostPick->setVisible(problem.isEmpty() == false && BoardHost::exePath().isEmpty());
	m_hostRequestBox->setVisible(state.hasRequest);
	m_hostCodeBox->setVisible(state.hasRequest == false);
	m_hostRenew->setVisible(state.ready && state.open == false && state.hasRequest == false);

	if (state.ready == false)
	{
		m_hostName->setText(problem.isEmpty() ? QStringLiteral("Запускаю трансляцию…") : QStringLiteral("Трансляция не запущена"));
		m_hostAddress->clear();
		m_hostCode->setText(QStringLiteral("— — —"));
		m_hostTimer->clear();
		return;
	}
	m_hostName->setText(QStringLiteral("Имя в сети: %1").arg(state.name.isEmpty() ? QStringLiteral("—") : state.name));
	m_hostAddress->setText(state.ip.isEmpty() ? QString()
												: QStringLiteral("IP-адрес: %1%2").arg(state.ip, state.port > 0 && state.port != 8765 ? QStringLiteral(":%1").arg(state.port) : QString()));
	if (state.hasRequest)
	{
		const auto& request = state.request;
		QStringList parts{request.name};
		if (request.model.isEmpty() == false)
		{
			parts << request.model;
		}
		parts << request.ip;
		m_hostRequest->setText(QStringLiteral("Доска просит привязку: %1").arg(parts.join(QStringLiteral(" · "))));
		m_hostSas->setText(spaced(request.sas));
		return;
	}
	if (state.open)
	{
		m_hostCode->setText(spaced(state.code.left(3)) + QStringLiteral("   ") + spaced(state.code.mid(3)));
		m_hostTimer->setText(QStringLiteral("Код действует ещё %1:%2").arg(state.secondsLeft / 60).arg(state.secondsLeft % 60, 2, 10, QLatin1Char('0')));
	}
	else
	{
		m_hostCode->setText(QStringLiteral("— — —"));
		m_hostTimer->setText(QStringLiteral("Код истёк."));
	}
}
