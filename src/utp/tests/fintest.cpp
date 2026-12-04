/*
    SPDX-FileCopyrightText: 2010 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include <array>
#include <cstddef>

#include <QObject>
#include <QTest>
#include <QTimer>

#include <util/log.h>
#include <utp/connection.h>
#include <utp/utpserver.h>

using namespace utp;
using namespace Qt::Literals::StringLiterals;

class FinTest : public QEventLoop
{
public:
    void accepted()
    {
        incoming = srv.acceptedConnection().toStrongRef();
        exit();
    }

    void endEventLoop()
    {
        exit();
    }

private:
    void initTestCase()
    {
        bt::InitLog(u"fintest.log"_s);

        port = 50000;
        while (port < 60000) {
            if (!srv.changePort(port)) {
                port++;
            } else {
                break;
            }
        }

        srv.setCreateSockets(false);
        srv.start();
    }

    void cleanupTestCase()
    {
        srv.stop();
    }

    void testConnect()
    {
        const net::Address addr(u"127.0.0.1"_s, port);
        connect(&srv, &utp::UTPServer::accepted, this, &FinTest::accepted, Qt::QueuedConnection);
        outgoing = srv.connectTo(addr).toStrongRef();
        QVERIFY(outgoing);
        QTimer::singleShot(5000, this, &FinTest::endEventLoop); // use a 5 second timeout
        exec();
        QVERIFY(incoming);
    }

    void testFin()
    {
        bt::Out(SYS_UTP | LOG_DEBUG) << "testFin" << bt::endl;
        if (outgoing->connectionState() != ConnectionState::CONNECTED || incoming->connectionState() != ConnectionState::CONNECTED) {
            QSKIP("Not Connected", SkipAll);
            return;
        }

        constexpr auto test = "This is the fin test"_L1;
        outgoing->send(test);
        incoming->setBlocking(true);
        if (incoming->waitForData()) {
            std::array<std::byte, 100> tmp{};
            int ret = incoming->recv(tmp);
            QCOMPARE(ret, test.size());
            QCOMPARE(QByteArrayView{tmp}.first(test.size()), test);

            outgoing->close();
            if (incoming->connectionState() != ConnectionState::CLOSED) {
                incoming->waitForData();
            }

            // connection should be closed now
            ret = incoming->recv(tmp);
            QCOMPARE(incoming->connectionState(), ConnectionState::CLOSED);
            QCOMPARE(ret, -1);
        } else {
            QFAIL("No data received");
        }
    }

private:
    utp::UTPServer srv;
    int port;
    Connection::Ptr incoming;
    Connection::Ptr outgoing;
};

QTEST_MAIN(FinTest)
