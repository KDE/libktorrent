/*
    SPDX-FileCopyrightText: 2010 Joris Guisson <joris.guisson@gmail.com>

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#include <array>
#include <cstring>
#include <iostream>

#include <QObject>
#include <QRandomGenerator>
#include <QTest>

#include <dht/key.h>
#include <mse/rc4encryptor.h>
#include <util/error.h>
#include <util/functions.h>

class RC4EncryptorTest : public QObject
{
    Q_OBJECT
public:
    bt::SHA1Hash randomKey()
    {
        std::array<bt::Uint32, 5> hash;
        for (size_t i = 0; i < hash.size(); i++) {
            hash[i] = QRandomGenerator::global()->generate();
        }
        return bt::SHA1Hash(as_bytes(QSpan{hash}));
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(bt::InitLibKTorrent());
    }

    void cleanupTestCase()
    {
    }

    void testRC4()
    {
        try {
            const bt::SHA1Hash dkey = randomKey();
            const bt::SHA1Hash ekey = randomKey();
            mse::RC4Encryptor a(dkey, ekey);
            mse::RC4Encryptor b(ekey, dkey);

            for (int i = 0; i < 1000; i++) {
                std::array<bt::Uint32, 256> data{};
                for (size_t j = 0; j < data.size(); j++) {
                    data[j] = QRandomGenerator::global()->generate();
                }

                const auto original_data = data;
                a.encryptReplace(as_writable_bytes(QSpan{data}));
                b.decrypt(as_writable_bytes(QSpan{data}));
                QCOMPARE(data, original_data);
            }
        } catch (bt::Error &err) {
            std::cout << "bt::Error caught: " << err.toString().toStdString() << std::endl;
            throw;
        }
    }
};

QTEST_MAIN(RC4EncryptorTest)

#include "rc4encryptortest.moc"
