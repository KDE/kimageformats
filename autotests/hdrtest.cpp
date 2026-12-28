// SPDX-License-Identifier: LGPL-2.1-only OR LGPL-3.0-only OR LicenseRef-KDE-Accepted-LGPL

#include <QBuffer>
#include <QCoreApplication>
#include <QImage>
#include <QImageReader>
#include <QTest>

#include <cmath>

class HdrTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QCoreApplication::removeLibraryPath(QStringLiteral(PLUGIN_DIR));
        QCoreApplication::addLibraryPath(QStringLiteral(PLUGIN_DIR));
    }

    void testExponent_data()
    {
        QTest::addColumn<int>("exponent");
        QTest::addColumn<int>("expectedExponent");

        QTest::newRow("lower-bound") << 97 << -31;
        QTest::newRow("lower-normal") << 98 << -30;
        QTest::newRow("neutral") << 128 << 0;
        QTest::newRow("upper-normal") << 158 << 30;
        QTest::newRow("upper-bound") << 159 << 31;
    }

    void testExponent()
    {
        QFETCH(int, exponent);
        QFETCH(int, expectedExponent);

        QByteArray data(
            "#?RADIANCE\n"
            "FORMAT=32-bit_rle_rgbe\n"
            "\n"
            "-Y 1 +X 1\n");

        data.append(char(128));
        data.append(char(64));
        data.append(char(32));
        data.append(char(exponent));

        QBuffer buffer(&data);
        QVERIFY(buffer.open(QIODevice::ReadOnly));

        QImageReader reader(&buffer, "hdr");
        QImage image;

        QVERIFY2(reader.read(&image), qPrintable(reader.errorString()));

        QCOMPARE(image.size(), QSize(1, 1));
        QCOMPARE(image.format(), QImage::Format_RGBX32FPx4);

        const auto *pixel = reinterpret_cast<const float *>(image.constScanLine(0));

        const int channels[] = {128, 64, 32};
        const double scale = std::ldexp(1.0, expectedExponent);

        for (int c = 0; c < 3; ++c) {
            const double expected = channels[c] * scale / 255.0;

            QVERIFY(std::isfinite(pixel[c]));
            QVERIFY(pixel[c] > 0.0f);
            QVERIFY(std::abs(pixel[c] - expected) <= std::abs(expected) * 1e-6);
        }

        QCOMPARE(pixel[3], 1.0f);
    }
};

QTEST_GUILESS_MAIN(HdrTests)

#include "hdrtest.moc"
