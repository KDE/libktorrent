/*
    SPDX-FileCopyrightText: 2005 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "authenticatebase.h"

#include <array>

#include <dht/dhtbase.h>
#include <mse/encryptedpacketsocket.h>
#include <peer/peerid.h>
#include <torrent/globals.h>
#include <util/endian.h>
#include <util/log.h>
#include <util/sha1hash.h>

namespace bt
{
AuthenticateBase::AuthenticateBase()
    : finished(false)
    , local(false)
{
    connect(&timer, &QTimer::timeout, this, &AuthenticateBase::onTimeout);
    timer.setSingleShot(true);
    timer.start(5000);
    memset(handshake.data(), 0x00, 68);
    bytes_of_handshake_received = 0;
    ext_support = 0;
}

AuthenticateBase::AuthenticateBase(std::unique_ptr<mse::EncryptedPacketSocket> s)
    : sock(std::move(s))
    , finished(false)
    , local(false)
{
    connect(&timer, &QTimer::timeout, this, &AuthenticateBase::onTimeout);
    timer.setSingleShot(true);
    timer.start(5000);
    memset(handshake.data(), 0x00, 68);
    bytes_of_handshake_received = 0;
    ext_support = 0;
}

AuthenticateBase::~AuthenticateBase()
{
}

void AuthenticateBase::sendHandshake(const SHA1Hash &info_hash, const PeerID &our_peer_id)
{
    //  Out() << "AuthenticateBase::sendHandshake" << endl;
    if (!sock) {
        return;
    }

    std::array<std::byte, 68> hs;
    makeHandshake(hs, info_hash, our_peer_id);
    sock->sendData(hs);
}

void AuthenticateBase::makeHandshake(QSpan<std::byte> hs, const SHA1Hash &info_hash, const PeerID &our_peer_id)
{
    hs = hs.first(68);

    std::array<std::byte, 8> flags{};
    if (Globals::instance().getDHT().isRunning()) {
        flags[7] |= std::byte{0x01}; // DHT support
    }
    flags[5] |= std::byte{0x10}; // extension protocol
    flags[7] |= std::byte{0x04}; // fast extensions

    const char *pstr = "BitTorrent protocol";

    WriteUint8(hs, 0, 19);
    memcpy(hs.data() + 1, pstr, 19);
    memcpy(hs.data() + 20, flags.data(), flags.size());
    memcpy(hs.data() + 28, info_hash.getData(), 20);
    memcpy(hs.data() + 48, our_peer_id.data(), 20);
}

void AuthenticateBase::onReadyRead()
{
    const Uint32 ba = sock->bytesAvailable();
    //  Out() << "AuthenticateBase::onReadyRead " << ba << endl;
    if (ba == 0) {
        onFinish(false);
        return;
    }

    if (!sock || finished) {
        return;
    }

    // first see if we already have some bytes from the handshake
    if (bytes_of_handshake_received != 68) {
        // read remaining part
        const Uint32 to_read = 68 - bytes_of_handshake_received;
        bytes_of_handshake_received += sock->readData(QSpan{handshake}.subspan(bytes_of_handshake_received, to_read));

        if (bytes_of_handshake_received != 68) {
            // tell subclasses of a partial handshake
            handshakeReceived(false);
            return;
        }
    }

    if (ReadUint8(handshake, 0) != 19) {
        onFinish(false);
        return;
    }

    const char *pstr = "BitTorrent protocol";
    if (memcmp(pstr, handshake.data() + 1, 19) != 0) {
        onFinish(false);
        return;
    }

    if (Globals::instance().getDHT().isRunning() && (ReadUint8(handshake, 27) & 0x01)) {
        ext_support |= bt::DHT_SUPPORT;
    }

    if (ReadUint8(handshake, 27) & 0x04) {
        ext_support |= bt::FAST_EXT_SUPPORT;
    }

    if (ReadUint8(handshake, 25) & 0x10) {
        ext_support |= bt::EXT_PROT_SUPPORT;
    }

    handshakeReceived(true);
}

void AuthenticateBase::onError(int)
{
    if (finished) {
        return;
    }
    onFinish(false);
}

void AuthenticateBase::onTimeout()
{
    if (finished) {
        return;
    }

    Out(SYS_CON | LOG_DEBUG) << "Timeout occurred" << endl;
    onFinish(false);
}

void AuthenticateBase::onReadyWrite()
{
}
}

#include "moc_authenticatebase.cpp"
