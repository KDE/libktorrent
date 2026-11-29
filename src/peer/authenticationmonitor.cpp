/*
    SPDX-FileCopyrightText: 2005 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/
#include "authenticationmonitor.h"
#include "authenticatebase.h"
#include "peerconnector.h"
#include <cmath>
#include <mse/encryptedpacketsocket.h>
#include <util/functions.h>
#include <util/log.h>

namespace bt
{
AuthenticationMonitor AuthenticationMonitor::self;

AuthenticationMonitor::AuthenticationMonitor()
{
}

void AuthenticationMonitor::clear()
{
    std::list<AuthenticateBase *>::iterator itr = auths.begin();
    while (itr != auths.end()) {
        AuthenticateBase *ab = *itr;
        ab->deleteLater();
        ++itr;
    }
    auths.clear();
}

void AuthenticationMonitor::shutdown()
{
    // No more active PeerConnector's allowed
    PeerConnector::setMaxActive(0);
    clear();
}

void AuthenticationMonitor::add(AuthenticateBase *s)
{
    if (s) {
        auths.push_back(s);
    }
}

void AuthenticationMonitor::remove(AuthenticateBase *s)
{
    if (s) {
        auths.remove(s);
    }
}

void AuthenticationMonitor::update()
{
    if (auths.empty()) {
        return;
    }

    m_poll.reset();

    std::list<AuthenticateBase *>::iterator itr = auths.begin();
    while (itr != auths.end()) {
        AuthenticateBase *ab = *itr;
        if (ab->isFinished()) {
            ab->deleteLater();
            itr = auths.erase(itr);
        } else {
            mse::EncryptedPacketSocket *socket = ab->getSocket();
            if (socket) {
                net::SocketDevice *dev = socket->socketDevice();
                if (dev) {
                    const net::Poll::Mode m = socket->connecting() ? net::Poll::Mode::OUTPUT : net::Poll::Mode::INPUT;
                    dev->prepare(&m_poll, m);
                }
            }
            ++itr;
        }
    }

    if (m_poll.poll(50)) {
        handleData();
    }
}

void AuthenticationMonitor::handleData()
{
    std::list<AuthenticateBase *>::iterator itr = auths.begin();
    while (itr != auths.end()) {
        AuthenticateBase *ab = *itr;
        if (ab->isFinished()) {
            ab->deleteLater();
            itr = auths.erase(itr);
        } else {
            mse::EncryptedPacketSocket *socket = ab->getSocket();
            if (socket) {
                const net::SocketDevice *dev = socket->socketDevice();
                const bool r = dev && dev->ready(&m_poll, net::Poll::Mode::INPUT);
                const bool w = dev && dev->ready(&m_poll, net::Poll::Mode::OUTPUT);
                if (r) {
                    ab->onReadyRead();
                }
                if (w) {
                    ab->onReadyWrite();
                }
            }
            ++itr;
        }
    }
}

}
