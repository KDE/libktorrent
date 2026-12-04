/*
    SPDX-FileCopyrightText: 2010 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include <array>
#include <cstddef>

#include <QObject>
#include <QTest>
#include <QTimer>

#include <torrent/globals.h>
#include <util/log.h>
#include <utp/utpserver.h>
#include <utp/utpsocket.h>

using namespace utp;
using namespace Qt::Literals::StringLiterals;

class SocketTest : public QEventLoop
{
public:
    void accepted()
    {
        incoming = new UTPSocket(bt::Globals::instance().getUTPServer().acceptedConnection());
        exit();
    }

    void endEventLoop()
    {
        exit();
    }

private:
    void initTestCase()
    {
        bt::InitLog(u"sockettest.log"_s);
        incoming = outgoing = nullptr;

        port = 50000;
        while (port < 60000) {
            if (bt::Globals::instance().initUTPServer(port)) {
                break;
            } else {
                port++;
            }
        }

        bt::Globals::instance().getUTPServer().setCreateSockets(false);
    }

    void cleanupTestCase()
    {
        bt::Globals::instance().shutdownUTPServer();
        delete incoming;
        delete outgoing;
    }

    void testConnect()
    {
        const UTPServer &srv = bt::Globals::instance().getUTPServer();
        const net::Address addr(u"127.0.0.1"_s, port);
        connect(&srv, &UTPServer::accepted, this, &SocketTest::accepted, Qt::QueuedConnection);
        outgoing = new UTPSocket();
        outgoing->connectTo(addr);
        QTimer::singleShot(5000, this, &SocketTest::endEventLoop); // use a 5 second timeout
        exec();
        QVERIFY(incoming != nullptr);
        QVERIFY(incoming->connectSuccessful());
        QVERIFY(outgoing->connectSuccessful());
    }

    void testSend()
    {
        outgoing->setBlocking(true);
        incoming->setBlocking(true);
        constexpr auto test = "TEST"_L1;

        UTPSocket *a = incoming;
        UTPSocket *b = outgoing;
        for (int i = 0; i < 10; i++) {
            int ret = a->send(test);
            QCOMPARE(ret, test.size());

            std::array<std::byte, 20> tmp{};
            ret = b->recv(tmp);
            QCOMPARE(ret, test.size());
            QCOMPARE(QByteArrayView{tmp}.first(test.size()), test);
            std::swap(a, b);
        }
    }

    void testClose()
    {
        outgoing->setBlocking(true);
        incoming->close();
        std::array<std::byte, 20> tmp{};
        const int ret = outgoing->recv(tmp);
        QCOMPARE(ret, 0);
    }

    void testConnectionTimeout()
    {
        UTPSocket sock;
        const net::Address addr(u"127.0.0.1"_s, port + 1);
        sock.setBlocking(true);
        QVERIFY(!sock.connectTo(addr));
    }

    void testInvalidAddress()
    {
        UTPSocket sock;
        const net::Address addr(u"127.0.0.1"_s, 0);
        sock.setBlocking(true);
        QVERIFY(!sock.connectTo(addr));
    }

private:
    int port;
    utp::UTPSocket *incoming;
    utp::UTPSocket *outgoing;
};

QTEST_MAIN(SocketTest)
