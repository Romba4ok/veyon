// «Показать экран ученика»: ученический ПК (lab.dll, ScreenCastSource) шлёт свой экран кадрами /stream2
// на POST /pcrelay, этот ПК раздаёт их остальным ученикам по /pcstream. Кадры не перекодируются:
// хранится последняя группа кадров от ключевого (новый зритель видит картинку сразу), не успевающий
// зритель пропускает кадры до следующего ключевого, как у /stream2.
#pragma once

#include <QByteArray>
#include <QMutex>
#include <QMutexLocker>
#include <QWaitCondition>

#include <algorithm>
#include <chrono>
#include <deque>
#include <memory>
#include <vector>

class Relay
{
public:
	class Viewer
	{
	public:
		// следующий кадр; false - зритель закрыт; пустой chunk - прошло timeoutMs
		bool pop(QByteArray& chunk, int timeoutMs)
		{
			QMutexLocker l(&m);
			if (q.empty() && !closed)
				cv.wait(&m, unsigned(timeoutMs));
			if (closed)
				return false;
			chunk.clear();
			if (!q.empty())
			{
				chunk = std::move(q.front());
				q.pop_front();
				qt.pop_front();
			}
			return true;
		}

	private:
		friend class Relay;
		QMutex m;
		QWaitCondition cv;
		std::deque<QByteArray> q;
		std::deque<double> qt;
		bool skip = true, closed = false;
	};

	std::shared_ptr<Viewer> attach()
	{
		auto v = std::make_shared<Viewer>();
		QMutexLocker l(&m_lock);
		const double t = now();
		for (const auto& f : m_gop)
		{
			v->q.push_back(f);
			v->qt.push_back(t);
		}
		v->skip = m_gop.empty();
		m_viewers.push_back(v);
		return v;
	}

	void detach(const std::shared_ptr<Viewer>& v)
	{
		QMutexLocker l(&m_lock);
		m_viewers.erase(std::remove(m_viewers.begin(), m_viewers.end(), v), m_viewers.end());
	}

	int viewers() const
	{
		QMutexLocker l(&m_lock);
		return int(m_viewers.size());
	}

	// кадр целиком (14 байт заголовка и данные); type 1 - видео
	void frame(const QByteArray& f, bool key)
	{
		std::vector<std::shared_ptr<Viewer>> list;
		{
			QMutexLocker l(&m_lock);
			if (key)
			{
				m_gop.clear();
				m_gopBytes = 0;
			}
			if (key || !m_gop.empty())
			{
				m_gop.push_back(f);
				m_gopBytes += f.size();
				if (m_gopBytes > 16 * 1024 * 1024) // ключевых кадров давно нет - не копить
				{
					m_gop.clear();
					m_gopBytes = 0;
				}
			}
			m_last = now();
			list = m_viewers;
		}
		const double t = now();
		for (auto& v : list)
		{
			QMutexLocker l(&v->m);
			if (v->closed)
				continue;
			if (v->skip)
			{
				if (!key)
					continue;
				v->skip = false;
			}
			if (!v->qt.empty() && t - v->qt.front() > 1.0)
			{
				v->q.clear();
				v->qt.clear();
				v->skip = !key;
				if (!key)
					continue;
			}
			v->q.push_back(f);
			v->qt.push_back(t);
			v->cv.wakeOne();
		}
	}

	// источник сменился или ушёл: прежняя группа кадров больше не годится новым зрителям
	void reset()
	{
		QMutexLocker l(&m_lock);
		m_gop.clear();
		m_gopBytes = 0;
	}

	void closeAll()
	{
		std::vector<std::shared_ptr<Viewer>> list;
		{
			QMutexLocker l(&m_lock);
			list = m_viewers;
			m_gop.clear();
			m_gopBytes = 0;
		}
		for (auto& v : list)
		{
			QMutexLocker l(&v->m);
			v->closed = true;
			v->cv.wakeAll();
		}
	}

	double lastFrame() const
	{
		QMutexLocker l(&m_lock);
		return m_last;
	}

	static double now()
	{
		using namespace std::chrono;
		return duration<double>(steady_clock::now().time_since_epoch()).count();
	}

private:
	mutable QMutex m_lock;
	std::vector<std::shared_ptr<Viewer>> m_viewers;
	std::vector<QByteArray> m_gop;
	qint64 m_gopBytes = 0;
	double m_last = 0;
};
