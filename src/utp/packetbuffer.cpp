/*
    SPDX-FileCopyrightText: 2011 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "packetbuffer.h"
#include "utpprotocol.h"
#include <QMutex>
#include <QMutexLocker>
#include <list>

namespace utp
{
bt::BufferPool::Ptr PacketBuffer::pool;

PacketBuffer::PacketBuffer()
{
    if (!pool) {
        pool = bt::BufferPool::Ptr(new bt::BufferPool());
        pool->setWeakPointer(pool.toWeakRef());
    }
    buffer = QSharedPointer<bt::Buffer>(pool->get(MAX_SIZE).release());
}

PacketBuffer::~PacketBuffer()
{
}

void PacketBuffer::clearPool()
{
    pool.clear();
}

bool PacketBuffer::setHeader(const Header &hdr, bt::Uint32 extension_length)
{
    if (Header::size() - extension_length > headRoom()) {
        return false;
    }

    // NOTE: payload is written first to the end of the buffer to allow writing headers in front of it.
    m_packet = as_writable_bytes(QSpan{*buffer}).last(Header::size() + extension_length + m_payload_size);

    hdr.write(m_packet.first(Header::size()));
    m_extension_size = extension_length;
    return true;
}

bt::Uint32 PacketBuffer::fillData(bt::CircularBuffer &cbuf, bt::Uint32 to_read)
{
    // Make sure we leave enough room for a header
    if (to_read > MAX_SIZE - Header::size()) {
        to_read = MAX_SIZE - Header::size();
    }

    // Data is put at the end of the buffer, so we can put headers easily in front of it
    m_packet = as_writable_bytes(QSpan{*buffer}).last(to_read);
    cbuf.read(m_packet);
    m_payload_size = m_packet.size();

    return to_read;
}

bt::Uint32 PacketBuffer::fillData(QByteArrayView data)
{
    if (data.size() > MAX_SIZE) {
        data = data.first(MAX_SIZE);
    }

    m_packet = as_writable_bytes(QSpan{*buffer}).last(data.size());
    memcpy(m_packet.data(), data.data(), data.size());
    m_payload_size = m_packet.size();
    return data.size();
}

void PacketBuffer::fillDummyData(bt::Uint32 amount)
{
    m_packet = as_writable_bytes(QSpan{*buffer}).last(amount);
}

} /* namespace utp */
