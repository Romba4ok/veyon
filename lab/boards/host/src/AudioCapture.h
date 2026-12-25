// Звук ПК -> PCM 16 бит, 2 канала. Основной способ - звук приложений до устройства вывода (process loopback, Windows 10 2004
// и новее): на него не влияют громкость и «Без звука», поэтому колонки ПК можно глушить (как делала pc/server.py).
// Запасной - loopback устройства воспроизведения по умолчанию; тогда колонки не глушатся.
#pragma once

#include <QByteArray>
#include <QString>
#include <memory>

namespace Audio
{

class Loopback
{
public:
	Loopback();
	~Loopback();
	bool open(QString* error = nullptr);
	void close();
	bool stale(); // захват сломался или устройство по умолчанию уже другое: открыть заново
	QString name() const { return m_name; }
	bool appsOnly() const; // открыт process loopback: колонки можно глушить
	int rate() const { return m_rate; } // 44100 или 48000
	// всё, что накопилось с прошлого вызова; пусто, пока ничего не играет
	QByteArray drain();

private:
	struct Impl;
	bool openApps();
	std::unique_ptr<Impl> d;
	QString m_name;
	int m_rate = 48000;
};

// Колонки ПК на время трансляции. Прежнее состояние лежит в файле flag: если процесс убили, его вернёт restorePc().
// Счётчик внутри: при перезапуске потока старый и новый на миг держат колонки вдвоём.
void mutePc(const QString& flag);    // заглушить
void keepPcMuted(const QString& flag); // сняли «Без звука» клавишей или переключили вывод - заглушить снова
void unmutePc(const QString& flag);
void restorePc(const QString& flag); // вернуть, как было до трансляции (при старте программы)
// Во сколько раз ослабить звук для доски по ползунку громкости Windows. muting: «Без звука» поставили мы, оно не в счёт.
float pcGain(bool muting);

}
