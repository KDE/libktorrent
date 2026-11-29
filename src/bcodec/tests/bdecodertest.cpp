/*
 *  SPDX-FileCopyrightText: 2025 Jack Hill <jackhill3103@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QTest>

#include <bcodec/bdecoder.h>
#include <bcodec/bnode.h>
#include <util/error.h>
#include <util/log.h>

using namespace Qt::Literals::StringLiterals;

constexpr bool verbose = true;
constexpr auto max_depth = 256;

class BDecoderTest : public QEventLoop
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        bt::InitLog(u"bdecodertest.log"_s, false, true, true);
    }

    void testEmpty()
    {
        const QByteArray buffer = "";
        bt::BDecoder decoder(buffer, verbose);
        QCOMPARE(decoder.decode(), nullptr);
    }

    void testBadInput_data()
    {
        QTest::addColumn<QByteArray>("buffer");

        QTest::addRow("String incomplete") << "5"_ba;
        QTest::addRow("String incomplete2") << "5:"_ba;
        QTest::addRow("String incomplete with value") << "5:a"_ba;

        QTest::addRow("Int incomplete") << "i"_ba;
        QTest::addRow("Int incomplete with value") << "i1"_ba;
        QTest::addRow("Int ends too soon") << "ie"_ba;

        QTest::addRow("List incomplete") << "l"_ba;
        QTest::addRow("List incomplete with value") << "l5i1e"_ba;
        QTest::addRow("List ends too soon") << "l5i1ee"_ba;

        QTest::addRow("Dict incomplete") << "d"_ba;
        QTest::addRow("Dict incomplete with key") << "d1:a"_ba;
        QTest::addRow("Dict incomplete with key-separator") << "d1:a:"_ba;
        QTest::addRow("Dict incomplete with key-separator-value") << "d1:a:i2e"_ba;
        QTest::addRow("Dict with int key") << "di1e:i2ee"_ba;
        QTest::addRow("Dict with list key") << "dl1i1e:i2eee"_ba;
        QTest::addRow("Dict with dict key") << "dd1:ai1eee"_ba;
    }

    void testBadInput()
    {
        QFETCH(QByteArray, buffer);
        bt::BDecoder decoder(buffer, verbose);
        bool error = false;
        try {
            QCOMPARE(decoder.decode(), nullptr);
        } catch (bt::Error &e) {
            bt::Out(SYS_GEN | LOG_NOTICE) << e.toString() << bt::endl;
            error = true;
        }
        QVERIFY(error);
    }

    void testList()
    {
        const QByteArrayView buffer = "li1e3:kdeli2eed1:ai3eee";
        bt::BDecoder dec(buffer, verbose);

        bool error = false;
        try {
            const auto list = dec.decodeList();
            QVERIFY(list);

            QCOMPARE(list->getInt(0), 1);
            QCOMPARE(list->getByteArray(1), "kde");
            QCOMPARE(list->getList(2)->getBytes(), "li2ee");
            QCOMPARE(list->getDict(3)->getBytes(), "d1:ai3ee");
        } catch (bt::Error &e) {
            bt::Out(SYS_GEN | LOG_NOTICE) << e.toString() << bt::endl;
            error = true;
        }
        QVERIFY(!error);
    }

    void testDict()
    {
        const QByteArrayView buffer = "d1:ai1e1:bli2e3:kdee1:cd2:aai11eee";
        bt::BDecoder dec(buffer, verbose);

        bool error = false;
        try {
            const auto dict = dec.decodeDict();
            QVERIFY(dict);

            QCOMPARE(dict->getInt("a"), 1);
            QCOMPARE(dict->getList("b")->getBytes(), "li2e3:kdee");
            QCOMPARE(dict->getDict("c")->getBytes(), "d2:aai11ee");
        } catch (bt::Error &e) {
            bt::Out(SYS_GEN | LOG_NOTICE) << e.toString() << bt::endl;
            error = true;
        }
        QVERIFY(!error);
    }

    void testNestedStructures()
    {
        const QByteArrayView buffer = "d1:ai1e1:bli2e3:kded2:aali5eeee1:cd3:aaai11eee";
        bt::BDecoder dec(buffer, verbose);

        bool error = false;
        try {
            const auto dict = dec.decodeDict();
            QVERIFY(dict);

            QCOMPARE(dict->getInt("a"), 1);

            QCOMPARE(dict->getList("b")->getBytes(), "li2e3:kded2:aali5eeee");
            QCOMPARE(dict->getList("b")->getInt(0), 2);
            QCOMPARE(dict->getList("b")->getByteArrayView(1), "kde");
            QCOMPARE(dict->getList("b")->getDict(2)->getBytes(), "d2:aali5eee");
            QCOMPARE(dict->getList("b")->getDict(2)->getList("aa")->getBytes(), "li5ee");
            QCOMPARE(dict->getList("b")->getDict(2)->getList("aa")->getInt(0), 5);

            QCOMPARE(dict->getDict("c")->getBytes(), "d3:aaai11ee");
            QCOMPARE(dict->getDict("c")->getInt("aaa"), 11);
        } catch (bt::Error &e) {
            bt::Out(SYS_GEN | LOG_NOTICE) << e.toString() << bt::endl;
            error = true;
        }
        QVERIFY(!error);
    }

    void testDecodeUpToMaxDepth()
    {
        QByteArray buffer{max_depth, 'l'};
        buffer += QByteArray{max_depth, 'e'};
        bt::BDecoder dec(buffer, false);
        try {
            const auto dict = dec.decodeList();
            QVERIFY(dict);
        } catch (const bt::Error &e) {
            bt::Out(SYS_GEN | LOG_NOTICE) << e.toString() << bt::endl;
            QVERIFY(false);
        }
    }

    void testExceedsMaxDepth()
    {
        QByteArray buffer{max_depth + 1, 'l'};
        buffer += QByteArray{max_depth + 1, 'e'};
        bt::BDecoder dec(buffer, false);
        bool error = false;
        try {
            QCOMPARE(dec.decodeList(), nullptr);
        } catch (const bt::Error &e) {
            bt::Out(SYS_GEN | LOG_NOTICE) << e.toString() << bt::endl;
            error = true;
        }
        QVERIFY(error);
    }
};

QTEST_MAIN(BDecoderTest)

#include "bdecodertest.moc"
