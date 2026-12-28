// SPDX-License-Identifier: GPL-2.0-or-later
// Звук показа на ученическом ПК: кадры 3 потока caspian-host /pcstream (частота u32, каналы u8, 0, затем PCM s16le,
// без сжатия) -> waveOut. Декодер AAC Windows не используется: в одном процессе с декодером H.264 он останавливал
// картинку. Очередь короткая (около 0,3 с): звук не отстаёт от картинки, лишнее отбрасывается.
// CASPIAN_AUDIO_DRY - не играть (проверки на ПК разработчика), только считать.

#pragma once

#include <QByteArray>
#include <QtGlobal>

#include <windows.h>
#include <mmsystem.h>

#include <deque>
#include <vector>

class CastAudio
{
public:
	CastAudio() = default;
	CastAudio(const CastAudio&) = delete;
	CastAudio& operator=(const CastAudio&) = delete;

	~CastAudio()
	{
		close();
	}

	void feed(const QByteArray& frame)
	{
		if (frame.size() < 6 + 4)
		{
			return;
		}
		const auto h = reinterpret_cast<const uchar*>(frame.constData());
		const int rate = int(quint32(h[0]) | quint32(h[1]) << 8 | quint32(h[2]) << 16 | quint32(h[3]) << 24);
		const int channels = h[4];
		if (rate < 8000 || rate > 96000 || channels < 1 || channels > 2)
		{
			return;
		}
		if (rate != m_rate || channels != m_channels)
		{
			close();
			m_rate = rate;
			m_channels = channels;
			m_dry = qEnvironmentVariableIsSet("CASPIAN_AUDIO_DRY");
			if (m_dry == false && open() == false)
			{
				return;
			}
		}
		m_decoded += frame.size() - 6;
		if (m_dry == false)
		{
			play(frame.constData() + 6, DWORD(frame.size() - 6));
		}
	}

	// принято звука, байт PCM (для проверки castview_test)
	qint64 decoded() const
	{
		return m_decoded;
	}

private:
	struct Chunk
	{
		WAVEHDR header{};
		std::vector<char> data;
	};

	bool open()
	{
		WAVEFORMATEX format{};
		format.wFormatTag = WAVE_FORMAT_PCM;
		format.nChannels = WORD(m_channels);
		format.nSamplesPerSec = DWORD(m_rate);
		format.wBitsPerSample = 16;
		format.nBlockAlign = WORD(m_channels * 2);
		format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
		return waveOutOpen(&m_out, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR;
	}

	void play(const char* data, DWORD length)
	{
		if (m_out == nullptr || length == 0)
		{
			return;
		}
		// отыгранные куски - убрать; в очереди больше ~0,3 с - кусок пропускается (сеть принесла пачку, догоняем)
		while (m_queue.empty() == false && (m_queue.front()->header.dwFlags & WHDR_DONE))
		{
			waveOutUnprepareHeader(m_out, &m_queue.front()->header, sizeof(WAVEHDR));
			delete m_queue.front();
			m_queue.pop_front();
		}
		qint64 queued = 0;
		for (const auto chunk : m_queue)
		{
			queued += qint64(chunk->data.size());
		}
		if (queued > qint64(m_rate) * m_channels * 2 * 3 / 10)
		{
			return;
		}
		auto chunk = new Chunk;
		chunk->data.assign(data, data + length);
		chunk->header.lpData = chunk->data.data();
		chunk->header.dwBufferLength = length;
		if (waveOutPrepareHeader(m_out, &chunk->header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
			waveOutWrite(m_out, &chunk->header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
		{
			delete chunk;
			return;
		}
		m_queue.push_back(chunk);
	}

	void close()
	{
		if (m_out)
		{
			waveOutReset(m_out);
			for (auto chunk : m_queue)
			{
				waveOutUnprepareHeader(m_out, &chunk->header, sizeof(WAVEHDR));
				delete chunk;
			}
			m_queue.clear();
			waveOutClose(m_out);
			m_out = nullptr;
		}
		m_rate = m_channels = 0;
	}

	HWAVEOUT m_out = nullptr;
	std::deque<Chunk*> m_queue;
	int m_rate = 0, m_channels = 0;
	bool m_dry = false;
	qint64 m_decoded = 0;
};
