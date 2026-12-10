// SPDX-License-Identifier: GPL-2.0-or-later
// Общий вид окон команд (цель, поля, «Отмена» и действие) и недавние записи.
// Компилируется в каждый плагин, у которого есть такое окно.

#pragma once

#include <functional>

#include <QDialog>
#include <QListWidget>

#include "ComputerControlInterface.h"
#include "MapTheme.h"

class QLabel;
class QPushButton;
class QVBoxLayout;
class VeyonMasterInterface;

namespace Configuration { class Object; }

// недавние записи живут в настройках пользователя Veyon Master
namespace CommandHistory
{

constexpr int Limit = 5;

// пароли и ключи в историю не пишутся
bool looksSecret(const QString& value);
QStringList read(Configuration::Object& config, const QString& key);
// повтор поднимается наверх; пустое и похожее на пароль пропускается
void add(Configuration::Object& config, const QString& key, const QString& value);
void clear(Configuration::Object& config, const QString& key);

}


// список записей: щелчок и Enter только заполняют форму, команду не запускают
class CommandList : public QListWidget
{
public:
	explicit CommandList(const char* name);

	void addEntry(MapTheme::Icon icon, const QString& title, const QString& subtitle, const QString& value,
				  const QString& id = {});
	// вызывается после наполнения: пустой список говорит об этом сам
	void showPlaceholder();
	// >0: высота по числу записей, но не больше стольких строк; 0 — постоянная
	int visibleRows = 0;

	std::function<void(const QString&)> picked;
	// Delete на записи; получает id, переданный в addEntry
	std::function<void(const QString&)> removed;

protected:
	void keyPressEvent(QKeyEvent* event) override;

private:
	void pick(const QListWidgetItem* item);
};


class QHBoxLayout;

class CommandDialog : public QDialog
{
	Q_OBJECT
public:
	CommandDialog(MapTheme::Icon icon, const QString& title, const QString& action,
				  VeyonMasterInterface& master, const ComputerControlInterfaceList& computers);

	// «ПК-04 · Кабинет 604» или «Все показанные ПК: 8 · Кабинет 604»
	static QString targetText(const ComputerControlInterfaceList& computers, bool allShown);

	// строка под заголовком, сам заголовок и дополнения в нижней панели
	void setSubtitle(const QString& text);
	void setHeading(const QString& text);
	void addFooterButton(QPushButton* button);
	QLabel* summary();

	QVBoxLayout* body() const
	{
		return m_body;
	}

	QPushButton* actionButton() const
	{
		return m_action;
	}

	QPushButton* cancelButton() const
	{
		return m_cancel;
	}

	Configuration::Object& userConfig() const;

	VeyonMasterInterface& master() const
	{
		return m_master;
	}

	const ComputerControlInterfaceList& computers() const
	{
		return m_computers;
	}

	// скрытая подпись об ошибке под полем
	QLabel* addError(QVBoxLayout* layout, const char* name);
	static void showError(QLabel* label, const QString& text);
	// красная рамка у поля, пока видна его подпись об ошибке
	static void markField(QLabel* error, QWidget* field);

	// раскрываемый блок, сначала закрыт
	QVBoxLayout* addSection(const QString& title, const char* name, QVBoxLayout* into = nullptr);

	// «Очистить» и список недавних значений ключа key
	QWidget* createRecent(const QString& heading, const QString& key, const char* name, MapTheme::Icon icon,
						  const std::function<void(const QString&)>& fill);

	// false — команда работает и с ПК, где Veyon не отвечает (установка по WinRM)
	bool needsConnection = true;
	// проверка полей; false — окно остаётся
	std::function<bool()> validate;
	// вместо закрытия после проверки (окна с ходом передачи)
	std::function<void()> confirmed;
	// «Отмена» и Esc; true — окно остаётся
	std::function<bool()> cancelled;

	void accept() override;
	void setVisible(bool visible) override;
	void reject() override;

private:
	VeyonMasterInterface& m_master;
	const ComputerControlInterfaceList m_computers;
	QVBoxLayout* m_body;
	QVBoxLayout* m_layout = nullptr;
	QHBoxLayout* m_footer = nullptr;
	QLabel* m_heading = nullptr;
	QLabel* m_summary = nullptr;
	QLabel* m_targetError;
	QPushButton* m_action;
	QPushButton* m_cancel;
};
