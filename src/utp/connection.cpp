/*
    SPDX-FileCopyrightText: 2009 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include "connection.h"
#include "delaywindow.h"
#include "localwindow.h"
#include "remotewindow.h"
#include <QEvent>
#include <QFile>
#include <QTextStream>
#include <QThread>
#include <climits>
#include <ctime>
#include <util/endian.h>
#include <util/functions.h>
#include <util/log.h>
#include <util/sha1hash.h>

using namespace bt;
using namespace Qt::Literals::StringLiterals;

namespace utp
{
Connection::TransmissionError::TransmissionError(const char *file, int line)
    : location(u"TransmissionError in %1 at line %2\n"_s.arg(QLatin1StringView(file)).arg(line))
{
    Out(SYS_GEN | LOG_DEBUG) << location << endl;
}

Connection::Connection(bt::Uint16 recv_connection_id, Type type, const net::Address &remote, Transmitter *transmitter)
    : transmitter(transmitter)
    , blocking(false)
{
    stats.type = type;
    stats.remote = remote;
    stats.recv_connection_id = recv_connection_id;
    stats.reply_micro = 0;
    stats.eof_seq_nr = -1;
    local_wnd = new LocalWindow(128 * 1024);
    remote_wnd = new RemoteWindow();
    delay_window = new DelayWindow();
    fin_sent = false;
    stats.rtt = 100;
    stats.rtt_var = 0;
    stats.timeout = 1000;
    stats.packet_size = 1500 - IP_AND_UDP_OVERHEAD - sizeof(utp::Header);
    stats.last_window_size_transmitted = 128 * 1024;
    if (type == Type::OUTGOING) {
        stats.send_connection_id = recv_connection_id + 1;
    } else {
        stats.send_connection_id = recv_connection_id - 1;
        stats.state = ConnectionState::IDLE;
        stats.seq_nr = 5;
    }

    stats.bytes_received = 0;
    stats.bytes_sent = 0;
    stats.packets_received = 0;
    stats.packets_sent = 0;
    stats.bytes_lost = 0;
    stats.packets_lost = 0;
    stats.readable = stats.writeable = false;
}

Connection::~Connection()
{
    delete local_wnd;
    delete remote_wnd;
    delete delay_window;
}

void Connection::startConnecting()
{
    if (stats.type == Type::OUTGOING) {
        sendSYN();
    }
}

#if 0
static void DumpPacket(const Header & hdr, const SelectiveAck* sack)
{
    Out(SYS_UTP | LOG_NOTICE) << "==============================================" << endl;
    Out(SYS_UTP | LOG_NOTICE) << "UTP: Packet Header: " << endl;
    Out(SYS_UTP | LOG_NOTICE) << "type:                              " << TypeToString(hdr.type) << endl;
    Out(SYS_UTP | LOG_NOTICE) << "version:                           " << hdr.version << endl;
    Out(SYS_UTP | LOG_NOTICE) << "extension:                         " << hdr.extension << endl;
    Out(SYS_UTP | LOG_NOTICE) << "connection_id:                     " << hdr.connection_id << endl;
    Out(SYS_UTP | LOG_NOTICE) << "timestamp_microseconds:            " << hdr.timestamp_microseconds << endl;
    Out(SYS_UTP | LOG_NOTICE) << "timestamp_difference_microseconds: " << hdr.timestamp_difference_microseconds << endl;
    Out(SYS_UTP | LOG_NOTICE) << "wnd_size:                          " << hdr.wnd_size << endl;
    Out(SYS_UTP | LOG_NOTICE) << "seq_nr:                            " << hdr.seq_nr << endl;
    Out(SYS_UTP | LOG_NOTICE) << "ack_nr:                            " << hdr.ack_nr << endl;
    Out(SYS_UTP | LOG_NOTICE) << "==============================================" << endl;
    if (!sack)
        return;

    Out(SYS_UTP | LOG_NOTICE) << "SelectiveAck:                      " << endl;
    Out(SYS_UTP | LOG_NOTICE) << "extension:                         " << sack->extension << endl;
    Out(SYS_UTP | LOG_NOTICE) << "length:                            " << sack->length << endl;
    Out(SYS_UTP | LOG_NOTICE) << "bitmask:                           " << hex(sack->bitmask[0]) << endl;
    Out(SYS_UTP | LOG_NOTICE) << "bitmask:                           " << hex(sack->bitmask[1]) << endl;
    Out(SYS_UTP | LOG_NOTICE) << "bitmask:                           " << hex(sack->bitmask[2]) << endl;
    Out(SYS_UTP | LOG_NOTICE) << "bitmask:                           " << hex(sack->bitmask[3]) << endl;
    Out(SYS_UTP | LOG_NOTICE) << "==============================================" << endl;
}
#endif

ConnectionState Connection::handlePacket(const PacketParser &parser, std::unique_ptr<bt::Buffer> packet)
{
    const QMutexLocker lock(&mutex);
    stats.packets_received++;

    const Header *hdr = parser.header();
    const SelectiveAck *sack = parser.selectiveAck();
    const int data_off = parser.dataOffset();

    // DumpPacket(*hdr,sack);

    const auto window_factor = remote_wnd->packetReceived(hdr, sack, this);
    updateDelayMeasurement(hdr, window_factor);
    switch (stats.state) {
    case ConnectionState::SYN_SENT:
        // now we should have a state packet
        if (hdr->type == ST_STATE) {
            // connection estabished
            stats.state = ConnectionState::CONNECTED;
            local_wnd->setLastSeqNr(hdr->seq_nr - 1);
            if (blocking) {
                connected.wakeAll();
            }
            stats.timeout = 1000;
            Out(SYS_UTP | LOG_NOTICE) << "UTP: established connection with " << stats.remote.toString() << endl;
        } else {
            sendReset();
            stats.state = ConnectionState::CLOSED;
            if (blocking) {
                data_ready.wakeAll();
            }
        }
        break;
    case ConnectionState::IDLE:
        if (hdr->type == ST_SYN) {
            // Send back a state packet
            local_wnd->setLastSeqNr(hdr->seq_nr);
            sendState();
            stats.state = ConnectionState::CONNECTED;
            stats.timeout = 1000;
            Out(SYS_UTP | LOG_NOTICE) << "UTP: established connection with " << stats.remote.toString() << endl;
        } else {
            sendReset();
            stats.state = ConnectionState::CLOSED;
            if (blocking) {
                data_ready.wakeAll();
            }
        }
        break;
    case ConnectionState::CONNECTED:
        if (hdr->type == ST_DATA) {
            // push data into local window
            if (!local_wnd->packetReceived(hdr, std::move(packet), data_off)) {
                // Panick
                sendReset();
                stats.state = ConnectionState::CLOSED;
                if (blocking) {
                    data_ready.wakeAll();
                }
            } else {
                // send back an ACK
                sendStateOrData();
                if (blocking && local_wnd->isReadable() > 0) {
                    data_ready.wakeAll();
                }
            }
        } else if (hdr->type == ST_STATE) {
            // try to send more data packets
            sendPackets();
            if (blocking && local_wnd->isReadable() > 0) {
                data_ready.wakeAll();
            }
        } else if (hdr->type == ST_FIN) {
            stats.eof_seq_nr = hdr->seq_nr;
            // other side now has closed the connection
            stats.state = ConnectionState::FINISHED; // state becomes finished
            sendPackets();
            checkIfClosed();
            if (blocking && local_wnd->isReadable() > 0) {
                data_ready.wakeAll();
            }
        } else {
            sendReset();
            stats.state = ConnectionState::CLOSED;
            if (blocking) {
                data_ready.wakeAll();
            }
        }
        break;
    case ConnectionState::FINISHED:
        if (hdr->type == ST_DATA) {
            if (SeqNrCmpSE(hdr->seq_nr, stats.eof_seq_nr)) {
                // push data into local window
                if (!local_wnd->packetReceived(hdr, std::move(packet), data_off)) {
                    // Panick
                    sendReset();
                    stats.state = ConnectionState::CLOSED;
                    if (blocking) {
                        data_ready.wakeAll();
                    }
                    break;
                }
            }

            // send back an ACK
            sendStateOrData();
            if (stats.state == ConnectionState::FINISHED && !fin_sent && output_buffer.empty()) {
                sendFIN();
                fin_sent = true;
            }
            checkIfClosed();
            if (blocking && local_wnd->isReadable() > 0) {
                data_ready.wakeAll();
            }
        } else if (hdr->type == ST_STATE) {
            // try to send more data packets
            sendPackets();
            checkIfClosed();
            if (blocking && local_wnd->isReadable() > 0) {
                data_ready.wakeAll();
            }
        } else if (hdr->type == ST_FIN) {
            stats.eof_seq_nr = hdr->seq_nr;
            sendPackets();
            checkIfClosed();
            if (blocking && local_wnd->isReadable() > 0) {
                data_ready.wakeAll();
            }
        } else {
            sendReset();
            stats.state = ConnectionState::CLOSED;
            if (blocking) {
                data_ready.wakeAll();
            }
        }
        break;
    case ConnectionState::CLOSED:
        break;
    }

    checkState();
    startTimer();
    return stats.state;
}

void Connection::checkState()
{
    // Check if we have become readable or writeable, and notify if necessary
    const bool r = local_wnd->isReadable() > 0 || stats.state == ConnectionState::CLOSED;
    const bool w = remote_wnd->availableSpace() > 0 && stats.state == ConnectionState::CONNECTED;
    const bool r_changed = !stats.readable && r;
    const bool w_changed = !stats.writeable && w;
    stats.readable = r;
    stats.writeable = w;

    mutex.unlock();
    // Temporary unlock the mutex to avoid a deadlock
    if (r_changed || w_changed) {
        transmitter->stateChanged(self.toStrongRef(), r_changed, w_changed);
    }
    mutex.lock();
}

void Connection::checkIfClosed()
{
    // Check if we need to go to the closed state
    // We can do this if all our packets have been acked and the local window
    // has been fully read
    if (stats.state == ConnectionState::FINISHED && remote_wnd->allPacketsAcked() && local_wnd->isEmpty()) {
        stats.state = ConnectionState::CLOSED;
        Out(SYS_UTP | LOG_NOTICE) << "UTP: Connection " << stats.recv_connection_id << "|" << stats.send_connection_id << " closed " << endl;
        if (blocking) {
            data_ready.wakeAll();
        }
    }
}

void Connection::updateRTT(const utp::Header *hdr, bt::Uint32 packet_rtt, bt::Uint32 packet_size)
{
    Q_UNUSED(hdr);
    const int delta = stats.rtt - (int)packet_rtt;
    stats.rtt_var += (qAbs(delta) - stats.rtt_var) / 4;
    stats.rtt += ((int)packet_rtt - stats.rtt) / 8;
    stats.timeout = qMax(stats.rtt + stats.rtt_var * 4, 500);
    stats.bytes_sent += packet_size;
}

void Connection::sendPacket(Uint32 type, Uint16 p_ack_nr)
{
    const bt::Uint32 extension_length = extensionLength();

    PacketBuffer packet;
    const TimeValue tv;

    Header hdr;
    hdr.version = 1;
    hdr.type = type;
    hdr.extension = extension_length == 0 ? 0 : SELECTIVE_ACK_ID;
    hdr.connection_id = type == ST_SYN ? stats.recv_connection_id : stats.send_connection_id;
    hdr.timestamp_microseconds = tv.timestampMicroSeconds();
    hdr.timestamp_difference_microseconds = stats.reply_micro;
    hdr.wnd_size = stats.last_window_size_transmitted = local_wnd->availableSpace();
    hdr.seq_nr = stats.seq_nr;
    hdr.ack_nr = p_ack_nr;
    packet.setHeader(hdr, extension_length);

    if (extension_length > 0) {
        const auto ext_data = packet.extensionData();
        SelectiveAck sack;
        sack.extension = 0;
        sack.length = extension_length - 2;
        sack.bitmask = reinterpret_cast<Uint8 *>(ext_data.data()) + 2;
        bt::WriteUint8(ext_data, 0, sack.extension);
        bt::WriteUint8(ext_data, 1, sack.length);
        local_wnd->fillSelectiveAck(&sack);
    }

    if (!transmitter->sendTo(self.toStrongRef(), packet)) {
        throw TransmissionError(__FILE__, __LINE__);
    }

    last_packet_sent = tv;
    stats.packets_sent++;
    startTimer();
}

void Connection::sendSYN()
{
    stats.seq_nr = 1;
    stats.state = ConnectionState::SYN_SENT;
    stats.timeout = CONNECT_TIMEOUT;
    sendPacket(ST_SYN, 0);
    stats.seq_nr++;
}

void Connection::sendState()
{
    sendPacket(ST_STATE, local_wnd->lastSeqNr());
}

void Connection::sendFIN()
{
    sendPacket(ST_FIN, local_wnd->lastSeqNr());
}

void Connection::sendReset()
{
    sendPacket(ST_RESET, local_wnd->lastSeqNr());
}

void Connection::updateDelayMeasurement(const utp::Header *hdr, double window_factor)
{
    const TimeValue now;
    const bt::Uint32 tms = now.timestampMicroSeconds();
    if (tms > hdr->timestamp_microseconds) {
        stats.reply_micro = tms - hdr->timestamp_microseconds;
    } else {
        stats.reply_micro = hdr->timestamp_difference_microseconds - tms;
    }

    // us suffix = microseconds
    const bt::Uint32 base_delay_us = delay_window->update(hdr, now.toTimeStamp());

    // base delay is the min packet delay over 2 minutes, including the packet we are currently checking. Hence it is guaranteed that this calculation will
    // never underflow.
    const bt::Uint32 our_delay_us = hdr->timestamp_difference_microseconds - base_delay_us;
    constexpr double control_target_us{CCONTROL_TARGET * 1000};
    const double off_target_us = control_target_us - static_cast<double>(our_delay_us);
    const double delay_factor = off_target_us / control_target_us;
    const double scaled_gain = MAX_CWND_INCREASE_PACKETS_PER_RTT * delay_factor * window_factor;

    remote_wnd->updateWindowSize(scaled_gain);
    if (remote_wnd->maxWindow() <= MIN_PACKET_SIZE) {
        stats.packet_size = MIN_PACKET_SIZE;
    } else if (remote_wnd->maxWindow() <= 1000) {
        stats.packet_size = 500;
    } else if (remote_wnd->maxWindow() <= 5000) {
        stats.packet_size = 1000;
    } else {
        stats.packet_size = 1500 - IP_AND_UDP_OVERHEAD - sizeof(utp::Header);
    }

    /*
    Out(SYS_UTP|LOG_DEBUG) << "base_delay " << base_delay << endl;
    Out(SYS_UTP|LOG_DEBUG) << "our_delay " << our_delay << endl;
    Out(SYS_UTP|LOG_DEBUG) << "off_target " << off_target << endl;
    Out(SYS_UTP|LOG_DEBUG) << "delay_factor " << delay_factor << endl;
    Out(SYS_UTP|LOG_DEBUG) << "window_factor " << window_factor << endl;
    Out(SYS_UTP|LOG_DEBUG) << "scaled_gain " << scaled_gain << endl;
    Out(SYS_UTP|LOG_DEBUG) << "packet_size " << stats.packet_size << endl;
    */
}

int Connection::send(QByteArrayView data)
{
    const QMutexLocker lock(&mutex);
    if (stats.state != ConnectionState::CONNECTED) {
        return -1;
    }

    // first put data in the output buffer then send packets
    const bt::Uint32 ret = output_buffer.write(data);
    sendPackets();
    stats.writeable = !output_buffer.full();
    return ret;
}

void Connection::sendPackets()
{
    // chop output_buffer data in packets and keep sending
    // until we are no longer allowed or the buffer is empty
    while (!output_buffer.empty() && remote_wnd->availableSpace() > 0) {
        bt::Uint32 to_read = qMin((bt::Uint32)output_buffer.size(), remote_wnd->availableSpace());
        to_read = qMin(to_read, stats.packet_size);
        to_read = qMin(to_read, PacketBuffer::MAX_SIZE - extensionLength() - Header::size());
        if (to_read == 0) {
            break;
        }

        PacketBuffer packet;
        packet.fillData(output_buffer, to_read);

        const TimeValue now;
        sendDataPacket(packet, stats.seq_nr, now);

        remote_wnd->addPacket(packet, stats.seq_nr, now.toTimeStamp());
        stats.seq_nr++;
    }

    if (stats.state == ConnectionState::FINISHED && !fin_sent && output_buffer.empty()) {
        sendFIN();
        fin_sent = true;
    } else {
        startTimer();
    }
}

void Connection::sendStateOrData()
{
    if (!output_buffer.empty() && remote_wnd->availableSpace() > 0) {
        sendPackets();
    } else {
        sendState();
    }
}

void Connection::sendDataPacket(PacketBuffer &packet, Uint16 seq_nr, const utp::TimeValue &now)
{
    const bt::Uint32 extension_length = extensionLength();

    Header hdr;
    hdr.version = 1;
    hdr.type = ST_DATA;
    hdr.extension = extension_length == 0 ? 0 : SELECTIVE_ACK_ID;
    hdr.connection_id = stats.send_connection_id;
    hdr.timestamp_microseconds = now.timestampMicroSeconds();
    hdr.timestamp_difference_microseconds = stats.reply_micro;
    hdr.wnd_size = stats.last_window_size_transmitted = local_wnd->availableSpace();
    hdr.seq_nr = seq_nr;
    hdr.ack_nr = local_wnd->lastSeqNr();
    if (!packet.setHeader(hdr, extension_length)) {
        // Not enough head room
        throw TransmissionError(__FILE__, __LINE__);
    }

    if (extension_length > 0) {
        const auto ext_data = packet.extensionData();
        SelectiveAck sack;
        sack.extension = 0;
        sack.length = extension_length - 2;
        sack.bitmask = reinterpret_cast<Uint8 *>(ext_data.data()) + 2;
        bt::WriteUint8(ext_data, 0, sack.extension);
        bt::WriteUint8(ext_data, 1, sack.length);
        local_wnd->fillSelectiveAck(&sack);
    }

    if (!transmitter->sendTo(self.toStrongRef(), packet)) {
        throw TransmissionError(__FILE__, __LINE__);
    }

    last_packet_sent = now;
    stats.packets_sent++;
}

void Connection::retransmit(PacketBuffer &packet, Uint16 p_seq_nr)
{
    const TimeValue now;
    sendDataPacket(packet, p_seq_nr, now);
    startTimer();
}

bt::Uint32 Connection::bytesAvailable() const
{
    const QMutexLocker lock(&mutex);
    return local_wnd->bytesAvailable();
}

bool Connection::isWriteable() const
{
    const QMutexLocker lock(&mutex);
    return remote_wnd->availableSpace() > 0 && stats.state == ConnectionState::CONNECTED;
}

int Connection::recv(QSpan<std::byte> buf)
{
    const QMutexLocker lock(&mutex);
    if (stats.state == ConnectionState::FINISHED) {
        checkIfClosed();
    }

    if (!local_wnd->bytesAvailable() && stats.state == ConnectionState::CLOSED) {
        return -1;
    }

    const bt::Uint32 ret = local_wnd->read(buf);
    // Update the window if there is room again
    if (stats.last_window_size_transmitted < 2000 && local_wnd->availableSpace() > 2000) {
        sendState();
    }

    stats.bytes_received += ret;
    stats.readable = local_wnd->isReadable();
    return ret;
}

bool Connection::waitUntilConnected()
{
    const QMutexLocker lock(&mutex);
    if (stats.state == ConnectionState::CONNECTED) {
        return true;
    }

    connected.wait(&mutex);
    return stats.state == ConnectionState::CONNECTED;
}

bool Connection::waitForData(Uint32 timeout)
{
    const QMutexLocker lock(&mutex);
    if (local_wnd->isReadable()) {
        return true;
    }

    data_ready.wait(&mutex, timeout == 0 ? ULONG_MAX : timeout);
    return local_wnd->isReadable();
}

void Connection::close()
{
    const QMutexLocker lock(&mutex);
    if (stats.state == ConnectionState::CONNECTED) {
        stats.state = ConnectionState::FINISHED;
        sendPackets();
    }
}

void Connection::reset()
{
    const QMutexLocker lock(&mutex);
    if (stats.state != ConnectionState::CLOSED) {
        sendReset();
        stats.state = ConnectionState::CLOSED;
        remote_wnd->clear();
        if (blocking) {
            data_ready.wakeAll();
        }
    }
}

void Connection::checkTimeout(const TimeValue &now)
{
    const QMutexLocker lock(&mutex);
    if (now >= stats.absolute_timeout) {
        handleTimeout();
    }
}

void Connection::handleTimeout()
{
    switch (stats.state) {
    case ConnectionState::SYN_SENT:
        // No answer to SYN, so just close the connection
        stats.state = ConnectionState::CLOSED;
        if (blocking) {
            connected.wakeAll();
        }
        break;
    case ConnectionState::FINISHED:
        stats.state = ConnectionState::CLOSED;
        if (blocking) {
            data_ready.wakeAll();
        }
        break;
    case ConnectionState::CONNECTED:
        remote_wnd->timeout(this);
        stats.packet_size = MIN_PACKET_SIZE;
        stats.timeout *= 2;

        if (stats.timeout >= MAX_TIMEOUT) {
            // If we have reached the max timeout, kill the connection
            Out(SYS_UTP | LOG_DEBUG) << "Connection " << stats.recv_connection_id << "|" << stats.send_connection_id << " max timeout reached, closing" << endl;
            stats.state = ConnectionState::FINISHED;
            sendReset();
        } else {
            sendPackets();
            if (TimeValue() - last_packet_sent > KEEP_ALIVE_TIMEOUT) {
                // Keep the connection alive
                sendState();
            }
        }
        break;
    case ConnectionState::IDLE:
        startTimer();
        break;
    case ConnectionState::CLOSED:
        break;
    }

    checkState();
    if (stats.state == ConnectionState::CLOSED) {
        transmitter->closed(self.toStrongRef());
    }
}

void Connection::dumpStats()
{
    Out(SYS_UTP | LOG_DEBUG) << "Connection " << stats.recv_connection_id << "|" << stats.send_connection_id << " stats:" << endl;
    Out(SYS_UTP | LOG_DEBUG) << "bytes_received   = " << stats.bytes_received << endl;
    Out(SYS_UTP | LOG_DEBUG) << "bytes_sent       = " << stats.bytes_sent << endl;
    Out(SYS_UTP | LOG_DEBUG) << "packets_received = " << stats.packets_received << endl;
    Out(SYS_UTP | LOG_DEBUG) << "packets_sent     = " << stats.packets_sent << endl;
    Out(SYS_UTP | LOG_DEBUG) << "bytes_lost       = " << stats.bytes_lost << endl;
    Out(SYS_UTP | LOG_DEBUG) << "packets_lost     = " << stats.packets_lost << endl;
    Out(SYS_UTP | LOG_DEBUG) << "local_window     = " << local_wnd->bytesAvailable() << endl;
}

bool Connection::allDataSent() const
{
    const QMutexLocker lock(&mutex);
    return remote_wnd->allPacketsAcked() && output_buffer.size() == 0;
}

void Connection::startTimer()
{
    stats.absolute_timeout = TimeValue();
    stats.absolute_timeout.addMilliSeconds(stats.timeout);
}

bt::Uint32 Connection::extensionLength() const
{
    const bt::Uint32 sack_bits = local_wnd->selectiveAckBits();
    if (sack_bits > 0) {
        return 2 + qMin(sack_bits / 8, (bt::Uint32)4);
    } else {
        return 0;
    }
}

///////////////////////////////////////////////////////

Transmitter::~Transmitter()
{
}
}

#include "moc_connection.cpp"
