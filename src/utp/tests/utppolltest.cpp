/*
    SPDX-FileCopyrightText: 2010 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include <array>
#include <cstddef>

#include <QObject>
#include <QTest>
#include <QTimer>

#include <net/poll.h>
#include <torrent/globals.h>
#include <util/bitset.h>
#include <util/log.h>
#include <utp/utpserver.h>
#include <utp/utpsocket.h>

using namespace utp;
using namespace net;
using namespace bt;
using namespace Qt::Literals::StringLiterals;

constexpr auto NUM_SOCKETS = 20;

class UTPPollTest : public QEventLoop
{
public:
    void accepted()
    {
        const utp::Connection::Ptr conn = bt::Globals::instance().getUTPServer().acceptedConnection();
        incoming[num_accepted++] = new UTPSocket(conn);
        Out(SYS_UTP | LOG_DEBUG) << "Accepted " << num_accepted << endl;
        if (num_accepted >= NUM_SOCKETS) {
            exit();
        }
    }

    void doConnect()
    {
        for (int i = 0; i < NUM_SOCKETS; i++) {
            outgoing[i] = new UTPSocket();
            outgoing[i]->setBlocking(false);
            outgoing[i]->connectTo(net::Address(u"127.0.0.1"_s, port));
        }
    }

    void endEventLoop()
    {
        exit();
    }

private:
    void initTestCase()
    {
        bt::InitLog(u"utppolltest.log"_s);

        port = 50000;
        while (port < 60000) {
            if (!bt::Globals::instance().initUTPServer(port)) {
                port++;
            } else {
                break;
            }
        }

        bt::Globals::instance().getUTPServer().setCreateSockets(false);
        num_accepted = 0;
        for (int i = 0; i < NUM_SOCKETS; i++) {
            outgoing[i] = incoming[i] = nullptr;
        }
    }

    void cleanupTestCase()
    {
        bt::Globals::instance().shutdownUTPServer();
        for (int i = 0; i < NUM_SOCKETS; i++) {
            delete outgoing[i];
            delete incoming[i];
        }
    }

    void testPollConnect()
    {
        poller.reset();
        Out(SYS_UTP | LOG_DEBUG) << "testPollConnect " << endl;
        utp::UTPSocket s;
        s.setBlocking(false);
        s.connectTo(net::Address(u"127.0.0.1"_s, port));
        s.prepare(&poller, Poll::Mode::OUTPUT);
        QCOMPARE_GT(poller.poll(), 0);
        QVERIFY(s.ready(&poller, Poll::Mode::OUTPUT));
        QVERIFY(s.connectSuccessful());
        poller.reset();

        // Purge accepted connection
        utp::UTPServer &srv = bt::Globals::instance().getUTPServer();
        srv.acceptedConnection();
    }

    void testConnect()
    {
        Out(SYS_UTP | LOG_DEBUG) << "testConnect " << endl;
        const utp::UTPServer &srv = bt::Globals::instance().getUTPServer();
        connect(&srv, &UTPServer::accepted, this, &UTPPollTest::accepted, Qt::QueuedConnection);

        QTimer::singleShot(0, this, &UTPPollTest::doConnect);
        QTimer::singleShot(5000, this, &UTPPollTest::endEventLoop); // use a 5 second timeout
        exec();
        QCOMPARE(num_accepted, NUM_SOCKETS);
        for (int i = 0; i < num_accepted; i++) {
            Out(SYS_UTP | LOG_DEBUG) << "Check OK incoming " << i << endl;
            QVERIFY(incoming[i]->ok());
        }
    }

    void testPollInput()
    {
        Out(SYS_UTP | LOG_DEBUG) << "testPollInput " << endl;
        constexpr auto test = "test\n"_L1;

        bt::BitSet bs(NUM_SOCKETS);
        poller.reset();
        while (!bs.allOn()) {
            for (int i = 0; i < NUM_SOCKETS; i++) {
                if (!bs.get(i)) {
                    outgoing[i]->prepare(&poller, net::Poll::Mode::OUTPUT);
                }
            }

            QCOMPARE_GT(poller.poll(1000), 0);
            for (int i = 0; i < NUM_SOCKETS; i++) {
                if (bs.get(i) || !outgoing[i]->ready(&poller, net::Poll::Mode::OUTPUT)) {
                    continue;
                }

                const int ret = outgoing[i]->send(test);
                QCOMPARE(ret, test.size());
                bs.set(i, true);
            }
        }

        bs.setAll(false);

        while (!bs.allOn()) {
            poller.reset();
            for (int i = 0; i < NUM_SOCKETS; i++) {
                if (!bs.get(i)) {
                    incoming[i]->prepare(&poller, Poll::Mode::INPUT);
                }
            }

            Out(SYS_GEN | LOG_DEBUG) << "Entering poll" << endl;
            QCOMPARE_GT(poller.poll(1000), 0);
            for (int i = 0; i < NUM_SOCKETS; i++) {
                if (!bs.get(i) && incoming[i]->ready(&poller, net::Poll::Mode::INPUT)) {
                    std::array<std::byte, 20> tmp;
                    QCOMPARE(incoming[i]->recv(tmp), test.size());
                    QCOMPARE(QByteArrayView{tmp}.first(test.size()), test);
                    bs.set(i, true);
                }
            }
        }

        poller.reset();
        QVERIFY(bs.allOn());
    }

    void testPollOutput()
    {
        poller.reset();
        Out(SYS_UTP | LOG_DEBUG) << "testPollOutput " << endl;
        for (int i = 0; i < NUM_SOCKETS; i++) {
            incoming[i]->prepare(&poller, Poll::Mode::OUTPUT);
        }

        QCOMPARE_GT(poller.poll(10000), 0);
        for (int i = 0; i < NUM_SOCKETS; i++) {
            QVERIFY(incoming[i]->ready(&poller, Poll::Mode::OUTPUT));
        }

        poller.reset();
    }

    void testPollClose()
    {
        Out(SYS_UTP | LOG_DEBUG) << "testPollClose " << endl;
        for (int i = 0; i < NUM_SOCKETS; i++) {
            incoming[i]->close();
            outgoing[i]->prepare(&poller, net::Poll::Mode::INPUT);
        }

        QCOMPARE_GT(poller.poll(), 0);
        poller.reset();
    }

private:
    int port;
    std::array<utp::UTPSocket *, NUM_SOCKETS> outgoing;
    std::array<utp::UTPSocket *, NUM_SOCKETS> incoming;
    int num_accepted;
    Poll poller;
};

QTEST_MAIN(UTPPollTest)
