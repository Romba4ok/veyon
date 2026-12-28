// SPDX-License-Identifier: GPL-2.0-or-later

#include <QApplication>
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
#include <QTabWidget>
#include <QVBoxLayout>

#include "CastSourcePicker.h"
#include "MapTheme.h"

namespace
{

constexpr int ThumbW = 240, ThumbH = 135;

// миниатюра в рамке одного размера: 16:9 с полями, чтобы плитки стояли ровно
QIcon tile(const QString& base64)
{
	QPixmap canvas(ThumbW, ThumbH);
	canvas.fill(MapTheme::Border);
	const auto image = QImage::fromData(QByteArray::fromBase64(base64.toLatin1()), "BMP");
	QPainter painter(&canvas);
	if (image.isNull() == false)
	{
		const auto size = image.size().scaled(ThumbW, ThumbH, Qt::KeepAspectRatio);
		painter.setRenderHint(QPainter::SmoothPixmapTransform);
		painter.drawImage(QRect((ThumbW - size.width()) / 2, (ThumbH - size.height()) / 2, size.width(), size.height()), image);
	}
	else
	{
		MapTheme::paintIcon(painter, MapTheme::Icon::Window, QRectF(ThumbW / 2 - 18, ThumbH / 2 - 18, 36, 36), MapTheme::TextSecondary);
	}
	painter.end();
	QIcon icon;
	icon.addPixmap(canvas, QIcon::Normal);
	icon.addPixmap(canvas, QIcon::Selected); // без синей заливки выделения поверх картинки
	return icon;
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
	// проверки без экрана (mapcheck, QT_QPA_PLATFORM=offscreen): модальное окно некому закрыть
	if ((QGuiApplication::platformName() == QLatin1String("offscreen") && qEnvironmentVariableIsSet("MAPCHECK_SOURCE_PICKER") == false) ||
		qEnvironmentVariableIsSet("CASPIAN_NO_SOURCE_PICKER"))
	{
		return true;
	}
	QApplication::setOverrideCursor(Qt::WaitCursor);
	const auto sources = hostCall(QStringLiteral("/api/sources"), {{QStringLiteral("thumb"), ThumbW}}, 8000);
	QApplication::restoreOverrideCursor();
	if (sources.value(QStringLiteral("ok")).toBool() == false)
	{
		return true; // caspian-host нет или он без выбора источника: показ как раньше (весь основной экран)
	}
	const auto current = sources.value(QStringLiteral("current")).toObject();
	const bool currentWindow = current.value(QStringLiteral("mode")).toString() == QLatin1String("window");

	MapTheme::Scrim scrim(parent);
	QDialog dialog(parent);
	dialog.setObjectName(QStringLiteral("castSourceDialog"));
	dialog.setWindowTitle(QStringLiteral("Что показывать"));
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
	auto heading = new QLabel(QStringLiteral("Что показывать"));
	heading->setProperty("kind", QStringLiteral("heading"));
	auto note = new QLabel(QStringLiteral("Весь экран или одно окно. Окно видно, даже если его закрыли другими окнами; "
										  "свёрнутое окно замирает, остальное на экране не показывается. Выбор действует и для досок."));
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
	tabs->addTab(windows, QStringLiteral("Окна"));
	rows->addWidget(tabs, 1);

	const auto monitorList = sources.value(QStringLiteral("monitors")).toArray();
	for (const auto& value : monitorList)
	{
		const auto m = value.toObject();
		const int index = m.value(QStringLiteral("index")).toInt();
		auto text = QStringLiteral("Экран %1%2\n%3×%4").arg(index + 1)
						.arg(m.value(QStringLiteral("primary")).toBool() ? QStringLiteral(" (основной)") : QString())
						.arg(m.value(QStringLiteral("w")).toInt()).arg(m.value(QStringLiteral("h")).toInt());
		auto item = new QListWidgetItem(tile(m.value(QStringLiteral("thumb")).toString()), text, screens);
		item->setData(Qt::UserRole, QJsonObject{{QStringLiteral("mode"), QStringLiteral("monitor")}, {QStringLiteral("monitor"), index}});
		item->setSizeHint(QSize(ThumbW + 16, ThumbH + 48));
		if (currentWindow == false && current.value(QStringLiteral("monitor")).toInt() == index)
		{
			screens->setCurrentItem(item);
		}
	}
	for (const auto& value : sources.value(QStringLiteral("windows")).toArray())
	{
		const auto w = value.toObject();
		const auto title = w.value(QStringLiteral("title")).toString();
		const auto exe = w.value(QStringLiteral("exe")).toString().section(QLatin1Char('.'), 0, 0);
		auto item = new QListWidgetItem(tile(w.value(QStringLiteral("thumb")).toString()), exe.isEmpty() ? title : title + QStringLiteral("\n") + exe, windows);
		item->setToolTip(title);
		item->setData(Qt::UserRole, QJsonObject{{QStringLiteral("mode"), QStringLiteral("window")},
												{QStringLiteral("hwnd"), w.value(QStringLiteral("hwnd")).toString()},
												{QStringLiteral("title"), title}});
		item->setSizeHint(QSize(ThumbW + 16, ThumbH + 48));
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
	if (screens->currentItem() == nullptr && screens->count() > 0)
	{
		screens->setCurrentRow(0);
	}
	tabs->setCurrentWidget(currentWindow && windows->currentItem() ? windows : screens);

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
	QObject::connect(screens, &QListWidget::currentItemChanged, &dialog, refresh);
	QObject::connect(windows, &QListWidget::currentItemChanged, &dialog, refresh);
	const auto apply = [&]() {
		auto item = chosen();
		if (item == nullptr)
		{
			return;
		}
		const auto answer = hostCall(QStringLiteral("/api/source"), item->data(Qt::UserRole).toJsonObject());
		if (answer.value(QStringLiteral("ok")).toBool() == false)
		{
			const auto text = answer.value(QStringLiteral("error")).toString();
			error->setText(text.isEmpty() ? QStringLiteral("Программа трансляции не ответила.") : text);
			error->show();
			return;
		}
		dialog.accept();
	};
	QObject::connect(go, &QPushButton::clicked, &dialog, apply);
	QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
	QObject::connect(screens, &QListWidget::itemDoubleClicked, &dialog, apply);
	QObject::connect(windows, &QListWidget::itemDoubleClicked, &dialog, apply);
	refresh();
	dialog.resize(3 * (ThumbW + 24) + 64, 560);
	return dialog.exec() == QDialog::Accepted;
}
