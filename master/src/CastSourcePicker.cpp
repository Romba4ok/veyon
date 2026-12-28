// SPDX-License-Identifier: GPL-2.0-or-later

#include <QApplication>
#include <QButtonGroup>
#include <QDialog>
#include <QEventLoop>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include "CastSourcePicker.h"
#include "MapTheme.h"

namespace
{

constexpr int ThumbW = 240, ThumbH = 135;

// миниатюра в рамке одного размера: 16:9 с полями, чтобы плитки стояли ровно
QIcon tile(const QImage& image, MapTheme::Icon placeholder = MapTheme::Icon::Window)
{
	QPixmap canvas(ThumbW, ThumbH);
	canvas.fill(MapTheme::Border);
	QPainter painter(&canvas);
	if (image.isNull() == false)
	{
		const auto size = image.size().scaled(ThumbW, ThumbH, Qt::KeepAspectRatio);
		painter.setRenderHint(QPainter::SmoothPixmapTransform);
		painter.drawImage(QRect((ThumbW - size.width()) / 2, (ThumbH - size.height()) / 2, size.width(), size.height()), image);
	}
	else
	{
		MapTheme::paintIcon(painter, placeholder, QRectF(ThumbW / 2 - 18, ThumbH / 2 - 18, 36, 36), MapTheme::TextSecondary);
	}
	painter.end();
	QIcon icon;
	icon.addPixmap(canvas, QIcon::Normal);
	icon.addPixmap(canvas, QIcon::Selected); // без синей заливки выделения поверх картинки
	return icon;
}

QIcon tile(const QString& base64, MapTheme::Icon placeholder = MapTheme::Icon::Window)
{
	return tile(QImage::fromData(QByteArray::fromBase64(base64.toLatin1()), "BMP"), placeholder);
}

QListWidget* grid(const char* name)
{
	auto list = new QListWidget;
	list->setObjectName(QLatin1String(name));
	list->setViewMode(QListView::IconMode);
	list->setIconSize(QSize(ThumbW, ThumbH));
	list->setGridSize(QSize(ThumbW + 24, ThumbH + 52));
	list->setResizeMode(QListView::Adjust);
	list->setMovement(QListView::Static);
	list->setWordWrap(true);
	list->setUniformItemSizes(true);
	list->setSelectionMode(QAbstractItemView::SingleSelection);
	list->setTextElideMode(Qt::ElideRight);
	list->setMinimumSize(3 * (ThumbW + 24) + 24, 2 * (ThumbH + 52) + 8);
	list->setStyleSheet(MapTheme::resolve(QStringLiteral(
		"QListWidget { background: @Surface; border: 1px solid @Border; border-radius: 8px; padding: 6px; }"
		"QListWidget::item { color: @TextPrimary; border: 2px solid transparent; border-radius: 8px; padding: 4px; }"
		"QListWidget::item:hover { background: @Background; }"
		"QListWidget::item:selected { background: @SelectedBackground; border-color: @Primary; color: @TextPrimary; }")));
	return list;
}

QListWidgetItem* addTile(QListWidget* list, const QIcon& icon, const QString& text, const QJsonObject& data)
{
	auto item = new QListWidgetItem(icon, text, list);
	item->setData(Qt::UserRole, data);
	item->setSizeHint(QSize(ThumbW + 16, ThumbH + 48));
	return item;
}

// choice == nullptr — показ на доски: только экраны и окна; иначе «Демонстрация»: ещё режим и экран ученика
bool run(QWidget* parent, const QString& action, CastSourcePicker::Choice* choice, const QVector<CastSourcePicker::Student>& students)
{
	// проверки без экрана (mapcheck, QT_QPA_PLATFORM=offscreen): модальное окно некому закрыть
	if ((QGuiApplication::platformName() == QLatin1String("offscreen") && qEnvironmentVariableIsSet("MAPCHECK_SOURCE_PICKER") == false) ||
		qEnvironmentVariableIsSet("CASPIAN_NO_SOURCE_PICKER"))
	{
		return true;
	}
	QApplication::setOverrideCursor(Qt::WaitCursor);
	const auto sources = CastSourcePicker::hostCall(QStringLiteral("/api/sources"), {{QStringLiteral("thumb"), ThumbW}}, 8000);
	QApplication::restoreOverrideCursor();
	const bool host = sources.value(QStringLiteral("ok")).toBool();
	if (host == false && choice == nullptr)
	{
		return true; // caspian-host нет или он без выбора источника: показ как раньше (весь основной экран)
	}
	const auto current = sources.value(QStringLiteral("current")).toObject();
	const bool currentWindow = current.value(QStringLiteral("mode")).toString() == QLatin1String("window");

	MapTheme::Scrim scrim(parent);
	QDialog dialog(parent);
	dialog.setObjectName(QStringLiteral("castSourceDialog"));
	const auto title = choice ? QStringLiteral("Демонстрация") : QStringLiteral("Что показывать");
	dialog.setWindowTitle(title);
	auto rows = new QVBoxLayout(&dialog);
	rows->setContentsMargins(20, 18, 20, 18);
	rows->setSpacing(12);

	auto head = new QHBoxLayout;
	head->setSpacing(12);
	auto mark = new QLabel;
	mark->setPixmap(MapTheme::badge(MapTheme::Icon::Cast, MapTheme::PrimaryPressed, MapTheme::PrimaryLight));
	head->addWidget(mark, 0, Qt::AlignTop);
	auto titles = new QVBoxLayout;
	titles->setSpacing(2);
	auto heading = new QLabel(title);
	heading->setProperty("kind", QStringLiteral("heading"));
	auto note = new QLabel(choice ? QStringLiteral("Что показать ученикам: весь экран, одно окно или экран ученика. Окно видно, даже если его закрыли "
												   "другими окнами; свёрнутое окно замирает, остальное на экране не показывается.")
								  : QStringLiteral("Весь экран или одно окно. Окно видно, даже если его закрыли другими окнами; "
												   "свёрнутое окно замирает, остальное на экране не показывается. Покажется только на досках, ученикам — нет."));
	note->setWordWrap(true);
	note->setProperty("kind", QStringLiteral("muted"));
	titles->addWidget(heading);
	titles->addWidget(note);
	head->addLayout(titles, 1);
	rows->addLayout(head);

	auto tabs = new QTabWidget;
	tabs->setObjectName(QStringLiteral("castSourceTabs"));
	auto screens = grid("castScreens");
	auto windows = grid("castWindows");
	tabs->addTab(screens, QStringLiteral("Экраны"));
	if (host)
	{
		tabs->addTab(windows, QStringLiteral("Окна"));
	}
	QListWidget* studentList = nullptr;
	if (choice && students.isEmpty() == false)
	{
		studentList = grid("castStudents");
		tabs->addTab(studentList, QStringLiteral("Экран ученика"));
	}
	rows->addWidget(tabs, 1);

	if (host)
	{
		for (const auto& value : sources.value(QStringLiteral("monitors")).toArray())
		{
			const auto m = value.toObject();
			const int index = m.value(QStringLiteral("index")).toInt();
			const auto text = QStringLiteral("Экран %1%2\n%3×%4").arg(index + 1)
								  .arg(m.value(QStringLiteral("primary")).toBool() ? QStringLiteral(" (основной)") : QString())
								  .arg(m.value(QStringLiteral("w")).toInt()).arg(m.value(QStringLiteral("h")).toInt());
			auto item = addTile(screens, tile(m.value(QStringLiteral("thumb")).toString(), MapTheme::Icon::Monitor), text,
								{{QStringLiteral("mode"), QStringLiteral("monitor")}, {QStringLiteral("monitor"), index}});
			if (currentWindow == false && current.value(QStringLiteral("monitor")).toInt() == index)
			{
				screens->setCurrentItem(item);
			}
		}
		for (const auto& value : sources.value(QStringLiteral("windows")).toArray())
		{
			const auto w = value.toObject();
			const auto name = w.value(QStringLiteral("title")).toString();
			auto exe = w.value(QStringLiteral("exe")).toString().section(QLatin1Char('.'), 0, 0);
			if (w.value(QStringLiteral("minimized")).toBool())
			{
				exe += QStringLiteral(" · свёрнуто"); // при выборе развернётся
			}
			else if (w.value(QStringLiteral("other_desktop")).toBool())
			{
				exe += QStringLiteral(" · другой рабочий стол");
			}
			auto item = addTile(windows, tile(w.value(QStringLiteral("thumb")).toString()), exe.isEmpty() ? name : name + QStringLiteral("\n") + exe,
								{{QStringLiteral("mode"), QStringLiteral("window")}, {QStringLiteral("hwnd"), w.value(QStringLiteral("hwnd")).toString()},
								 {QStringLiteral("title"), name}});
			item->setToolTip(name);
			if (currentWindow && w.value(QStringLiteral("hwnd")).toString() == current.value(QStringLiteral("hwnd")).toString())
			{
				windows->setCurrentItem(item);
			}
		}
		if (windows->count() == 0)
		{
			new QListWidgetItem(QStringLiteral("Нет открытых окон"), windows);
			windows->item(0)->setFlags(Qt::NoItemFlags);
		}
	}
	else
	{
		// без программы трансляции - прежняя демонстрация по VNC: только весь экран
		addTile(screens, tile(QImage(), MapTheme::Icon::Monitor), QStringLiteral("Весь экран"), {{QStringLiteral("mode"), QStringLiteral("monitor")}});
	}
	if (studentList)
	{
		for (int i = 0; i < students.size(); ++i)
		{
			addTile(studentList, tile(students[i].picture, MapTheme::Icon::Monitor), students[i].name, {{QStringLiteral("student"), i}});
		}
	}
	if (screens->currentItem() == nullptr && screens->count() > 0)
	{
		screens->setCurrentRow(0);
	}
	tabs->setCurrentWidget(host && currentWindow && windows->currentItem() ? windows : screens);

	// на весь экран (ввод учеников заблокирован) или в окне
	QRadioButton* fullscreen = nullptr;
	if (choice)
	{
		auto modes = new QHBoxLayout;
		modes->setSpacing(18);
		auto label = new QLabel(QStringLiteral("Как показать:"));
		label->setProperty("kind", QStringLiteral("subheading"));
		fullscreen = new QRadioButton(QStringLiteral("На весь экран — мышь и клавиатура учеников заблокированы"));
		fullscreen->setObjectName(QStringLiteral("castFullscreen"));
		auto window = new QRadioButton(QStringLiteral("В окне — ученики могут работать дальше"));
		window->setObjectName(QStringLiteral("castWindowMode"));
		auto group = new QButtonGroup(&dialog);
		group->addButton(fullscreen);
		group->addButton(window);
		(choice->fullscreen ? fullscreen : window)->setChecked(true);
		modes->addWidget(label);
		modes->addWidget(fullscreen);
		modes->addWidget(window);
		modes->addStretch(1);
		rows->addLayout(modes);
	}

	auto error = new QLabel;
	error->setProperty("kind", QStringLiteral("error"));
	error->setWordWrap(true);
	error->hide();
	rows->addWidget(error);

	auto buttons = new QHBoxLayout;
	buttons->addStretch(1);
	auto cancel = new QPushButton(QStringLiteral("Отмена"));
	cancel->setObjectName(QStringLiteral("castSourceCancel"));
	cancel->setAutoDefault(false);
	cancel->setCursor(Qt::PointingHandCursor);
	auto go = new QPushButton(action);
	go->setObjectName(QStringLiteral("castSourceGo"));
	go->setProperty("kind", QStringLiteral("primary"));
	go->setDefault(true);
	go->setCursor(Qt::PointingHandCursor);
	buttons->addWidget(cancel);
	buttons->addWidget(go);
	rows->addLayout(buttons);

	const auto chosen = [&]() -> QListWidgetItem* {
		auto list = qobject_cast<QListWidget*>(tabs->currentWidget());
		auto item = list ? list->currentItem() : nullptr;
		return item && (item->flags() & Qt::ItemIsSelectable) ? item : nullptr;
	};
	const auto refresh = [&]() { go->setEnabled(chosen() != nullptr); };
	QObject::connect(tabs, &QTabWidget::currentChanged, &dialog, refresh);
	for (auto list : dialog.findChildren<QListWidget*>())
	{
		QObject::connect(list, &QListWidget::currentItemChanged, &dialog, refresh);
	}
	const auto apply = [&]() {
		auto item = chosen();
		if (item == nullptr)
		{
			return;
		}
		auto data = item->data(Qt::UserRole).toJsonObject();
		if (choice)
		{
			choice->fullscreen = fullscreen->isChecked();
			choice->student = data.contains(QStringLiteral("student")) ? data.value(QStringLiteral("student")).toInt() : -1;
		}
		if (host && data.contains(QStringLiteral("mode")))
		{
			// выбор для учеников - только на время «Демонстрации»: потом caspian-host вернётся к прежнему (доски не останутся на этом окне)
			if (choice)
			{
				data.insert(QStringLiteral("temporary"), true);
			}
			const auto answer = CastSourcePicker::hostCall(QStringLiteral("/api/source"), data);
			if (answer.value(QStringLiteral("ok")).toBool() == false)
			{
				const auto text = answer.value(QStringLiteral("error")).toString();
				error->setText(text.isEmpty() ? QStringLiteral("Программа трансляции не ответила.") : text);
				error->show();
				return;
			}
		}
		dialog.accept();
	};
	QObject::connect(go, &QPushButton::clicked, &dialog, apply);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	for (auto list : dialog.findChildren<QListWidget*>())
	{
		QObject::connect(list, &QListWidget::itemDoubleClicked, &dialog, apply);
	}
	refresh();
	dialog.resize(3 * (ThumbW + 24) + 64, choice ? 600 : 560);
	return dialog.exec() == QDialog::Accepted;
}

}


QJsonObject CastSourcePicker::hostCall(const QString& path, const QJsonObject& body, int timeoutMs)
{
	QFile file(qEnvironmentVariable("APPDATA") + QStringLiteral("/CaspianScreen/window.url"));
	if (file.open(QIODevice::ReadOnly) == false)
	{
		return {};
	}
	const auto url = QString::fromUtf8(file.readAll()).trimmed();
	const auto base = url.section(QStringLiteral("/?t="), 0, 0);
	const auto token = url.section(QStringLiteral("/?t="), 1);
	if (base.startsWith(QStringLiteral("http://127.0.0.1:")) == false || token.isEmpty())
	{
		return {};
	}
	QNetworkAccessManager network;
	QNetworkRequest request(QUrl(base + path));
	request.setRawHeader("X-Token", token.toUtf8());
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
	request.setTransferTimeout(timeoutMs);
	auto reply = network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
	QEventLoop loop;
	QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	loop.exec();
	const auto answer = reply->error() == QNetworkReply::NoError ? QJsonDocument::fromJson(reply->readAll()).object() : QJsonObject();
	reply->deleteLater();
	return answer;
}


QString CastSourcePicker::currentText()
{
	return hostCall(QStringLiteral("/api/host")).value(QStringLiteral("source")).toString();
}


bool CastSourcePicker::pick(QWidget* parent, const QString& action)
{
	return run(parent, action, nullptr, {});
}


bool CastSourcePicker::pickDemo(QWidget* parent, Choice& choice, const QVector<Student>& students)
{
	return run(parent, QStringLiteral("Показать"), &choice, students);
}
