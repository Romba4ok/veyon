#include "TsMux.h"

#include <algorithm>

namespace Ts
{

static quint32 crc32mpeg(const QByteArray& d)
{
	quint32 crc = 0xFFFFFFFF;
	for (uchar b : d)
	{
		crc ^= quint32(b) << 24;
		for (int i = 0; i < 8; ++i)
			crc = (crc & 0x80000000) ? (crc << 1) ^ 0x04C11DB7 : crc << 1;
	}
	return crc;
}

static QByteArray section(int pid, quint8& cc, const QByteArray& table)
{
	QByteArray p(Packet, char(0xFF));
	p[0] = 0x47;
	p[1] = char(0x40 | (pid >> 8));
	p[2] = char(pid & 0xFF);
	p[3] = char(0x10 | (cc++ & 0x0F));
	p[4] = 0; // pointer_field
	memcpy(p.data() + 5, table.constData(), table.size());
	return p;
}

QByteArray Mux::tables()
{
	// PAT: программа 1 -> PMT 0x1000
	QByteArray pat;
	pat.append(char(0x00)).append(char(0xB0)).append(char(13)).append(char(0x00)).append(char(0x01)).append(char(0xC1)).append(char(0x00)).append(char(0x00));
	pat.append(char(0x00)).append(char(0x01)).append(char(0xE0 | (PidPmt >> 8))).append(char(PidPmt & 0xFF));
	quint32 c = crc32mpeg(pat);
	for (int i = 3; i >= 0; --i)
		pat.append(char((c >> (8 * i)) & 0xFF));
	// PMT: PCR на видео; H.264 (0x1B) и AAC ADTS (0x0F)
	QByteArray pmt;
	const int len = 5 + 4 + 5 + 5 + 4; // после поля длины: заголовок(5) + PCR_PID/prog_info(4) + два потока(5+5) + CRC(4)
	pmt.append(char(0x02)).append(char(0xB0)).append(char(len)).append(char(0x00)).append(char(0x01)).append(char(0xC1)).append(char(0x00)).append(char(0x00));
	pmt.append(char(0xE0 | (PidVideo >> 8))).append(char(PidVideo & 0xFF)).append(char(0xF0)).append(char(0x00));
	pmt.append(char(0x1B)).append(char(0xE0 | (PidVideo >> 8))).append(char(PidVideo & 0xFF)).append(char(0xF0)).append(char(0x00));
	pmt.append(char(0x0F)).append(char(0xE0 | (PidAudio >> 8))).append(char(PidAudio & 0xFF)).append(char(0xF0)).append(char(0x00));
	c = crc32mpeg(pmt);
	for (int i = 3; i >= 0; --i)
		pmt.append(char((c >> (8 * i)) & 0xFF));
	return section(0, m_ccPat, pat) + section(PidPmt, m_ccPmt, pmt);
}

static void putPts(QByteArray& b, int prefix, qint64 t)
{
	b.append(char((prefix << 4) | (((t >> 30) & 7) << 1) | 1));
	b.append(char((t >> 22) & 0xFF));
	b.append(char((((t >> 15) & 0x7F) << 1) | 1));
	b.append(char((t >> 7) & 0xFF));
	b.append(char(((t & 0x7F) << 1) | 1));
}

QByteArray Mux::pes(int pid, int streamId, const QByteArray& payload, qint64 pts90, bool key, bool withPcr, quint8& cc, qint64 pcr90)
{
	QByteArray head;
	head.append(char(0)).append(char(0)).append(char(1)).append(char(streamId));
	const int pesLen = pid == PidVideo ? 0 : int(payload.size() + 8); // у видео длина не задана, у звука точная
	head.append(char(pesLen >> 8)).append(char(pesLen & 0xFF));
	head.append(char(0x80)).append(char(0x80)).append(char(5)); // только PTS
	putPts(head, 2, pts90);
	const QByteArray data = head + payload;

	QByteArray out;
	int pos = 0;
	bool first = true;
	while (pos < data.size())
	{
		QByteArray p(Packet, char(0xFF));
		p[0] = 0x47;
		p[1] = char((first ? 0x40 : 0) | (pid >> 8));
		p[2] = char(pid & 0xFF);
		const bool pcrHere = first && withPcr;
		int adaptTotal = pcrHere ? 8 : 0; // байт adaptation field вместе с байтом длины
		const int room = Packet - 4 - adaptTotal;
		const int left = int(data.size()) - pos;
		const int take = std::min(room, left);
		if (take < room)
			adaptTotal = Packet - 4 - take; // последний пакет: остаток добивает adaptation field
		p[3] = char((adaptTotal > 0 ? 0x30 : 0x10) | (cc++ & 0x0F));
		int off = 4;
		if (adaptTotal > 0)
		{
			p[off++] = char(adaptTotal - 1);
			if (adaptTotal > 1)
			{
				quint8 flags = 0;
				if (first && key)
					flags |= 0x40; // random access
				if (pcrHere)
					flags |= 0x10;
				p[off++] = char(flags);
				if (pcrHere)
				{
					const qint64 base = pcr90 & 0x1FFFFFFFFLL;
					p[off++] = char(base >> 25);
					p[off++] = char(base >> 17);
					p[off++] = char(base >> 9);
					p[off++] = char(base >> 1);
					p[off++] = char(((base & 1) << 7) | 0x7E);
					p[off++] = 0;
				}
			}
			off = 4 + adaptTotal; // остаток уже заполнен 0xFF
		}
		memcpy(p.data() + off, data.constData() + pos, take);
		pos += take;
		out.append(p);
		first = false;
	}
	return out;
}

QByteArray Mux::video(const QByteArray& annexB, qint64 pts90, bool key)
{
	// AUD перед кадром: так делает ffmpeg, и декодеры доски рассчитывают на границу кадров
	static const QByteArray aud = QByteArray::fromHex("00000001 09F0");
	QByteArray out;
	if (key)
		out += tables();
	out += pes(PidVideo, 0xE0, aud + annexB, pts90 + 9000, key, true, m_ccV, pts90);
	return out;
}

QByteArray Mux::audio(const QByteArray& adts, qint64 pts90)
{
	return pes(PidAudio, 0xC0, adts, pts90 + 9000, false, false, m_ccA, 0);
}

int keyAt(const QByteArray& data)
{
	for (int i = 0; i + Packet <= data.size(); i += Packet)
	{
		const quint8 afc = quint8(data[i + 3]);
		if ((afc & 0x20) && quint8(data[i + 4]) > 0 && (quint8(data[i + 5]) & 0x50) == 0x50)
			return i;
	}
	return -1;
}

QByteArray stripAudio(const QByteArray& data)
{
	QByteArray out;
	out.reserve(data.size());
	for (int i = 0; i + Packet <= data.size(); i += Packet)
		if (pidOf(data.constData() + i) != PidAudio)
			out.append(data.constData() + i, Packet);
	return out;
}

}
