/*
    This file is part of the KDE project
    SPDX-FileCopyrightText: 2026 Alex Huber <dev.flu7x@gmail.com>

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "krz_p.h"

#include <kzip.h>

#include <QByteArrayView>
#include <QColorSpace>
#include <QFile>
#include <QIODevice>
#include <QImage>
#include <QLoggingCategory>
#include <QPainter>
#include <QXmlStreamReader>
#include <qhashfunctions.h>
#include <qobject.h>
#include <qxmlstream.h>

Q_DECLARE_LOGGING_CATEGORY(LOG_KRZPLUGIN)
Q_LOGGING_CATEGORY(LOG_KRZPLUGIN, "kf.imageformats.plugins.krz", QtWarningMsg)

#define KRZ_MAGIC QByteArrayView("application/x-krita")

void lzfExpand(const quint8 *in, int inSize, quint8 *out)
{
    const quint8 *inEnd = in + inSize;
    while (in < inEnd) {
        quint32 control = *in++;

        if (control < 32) {
            const int count = control + 1;
            std::memcpy(out, in, count);
            in += count;
            out += count;
        } else {
            int count = control >> 5;
            if (count == 7) {
                count += *in++;
            }
            count += 2;
            const int distance = ((control & 0x1f) << 8) + *in++ + 1;

            for (int i = 0; i < count; ++i) {
                out[i] = out[i - distance];
            }
            out += count;
        }
    }
}

QPainter::CompositionMode layerCompositionMode(const QString &compositeop)
{
    // No proper equivalent for color, divide, luminize or saturation
    if (compositeop == QStringLiteral("color")) {
        qCWarning(LOG_KRZPLUGIN) << "Color mode from Krita not supported, falling back to normal mode. Image will look different.";
    } else if (compositeop == QStringLiteral("divide")) {
        qCWarning(LOG_KRZPLUGIN) << "Divide mode from Krita not supported, falling back to normal mode. Image will look different.";
    } else if (compositeop == QStringLiteral("luminize")) {
        qCWarning(LOG_KRZPLUGIN) << "Luminize mode from Krita not supported, falling back to normal mode. Image will look different.";
    } else if (compositeop == QStringLiteral("saturation")) {
        qCWarning(LOG_KRZPLUGIN) << "Saturation mode from Krita not supported, falling back to normal mode. Image will look different.";
    }

    // clang-format off
    QMap<QString, QPainter::CompositionMode> table {
        {QStringLiteral("normal"),         QPainter::CompositionMode_SourceOver},
        {QStringLiteral("add"),            QPainter::CompositionMode_Plus},
        {QStringLiteral("burn"),           QPainter::CompositionMode_ColorBurn},
        {QStringLiteral("color"),          QPainter::CompositionMode_SourceOver},
        {QStringLiteral("dodge"),          QPainter::CompositionMode_ColorDodge},
        {QStringLiteral("darken"),         QPainter::CompositionMode_Darken},
        {QStringLiteral("divide"),         QPainter::CompositionMode_SourceOver},
        {QStringLiteral("erase"),          QPainter::CompositionMode_DestinationOut},
        {QStringLiteral("lighten"),        QPainter::CompositionMode_Lighten},
        {QStringLiteral("luminize"),       QPainter::CompositionMode_SourceOver},
        {QStringLiteral("multiply"),       QPainter::CompositionMode_Multiply},
        {QStringLiteral("overlay"),        QPainter::CompositionMode_Overlay},
        {QStringLiteral("saturation"),     QPainter::CompositionMode_SourceOver},
        {QStringLiteral("screen"),         QPainter::CompositionMode_Screen},
        {QStringLiteral("soft_light_svg"), QPainter::CompositionMode_SoftLight}
    };
    // clang-format on

    return table[compositeop];
}

struct Layer {
    QString fileName;
    QString layerType;
    QString blendMode;
    QString colorSpace;
    int x = 0;
    int y = 0;
    int opacity = 255;
    bool visible = true;
};

struct Document {
    QString name;
    QString colorSpace;
    QString backgroundColor;
    int width = 0;
    int height = 0;
    QList<Layer> layers;
};

QList<Layer> parseLayers(QXmlStreamReader &xml)
{
    QList<Layer> layers;

    while (!xml.atEnd()) {
        auto tokenType = xml.readNext();
        if (xml.isWhitespace()) {
            // xml reader often picks up the newline character before the next xml tag
            continue;
        }

        if (xml.name() == QStringLiteral("layers") && tokenType == QXmlStreamReader::EndElement) {
            return layers;
        } else if (xml.name() == QStringLiteral("layers") && tokenType == QXmlStreamReader::StartElement) {
            layers.append(parseLayers(xml));

        } else if (xml.name() == QStringLiteral("layer") && tokenType == QXmlStreamReader::StartElement) {
            const QXmlStreamAttributes attributes = xml.attributes();

            Layer layer;
            layer.fileName = attributes.value(QStringLiteral("filename")).toString();
            layer.layerType = attributes.value(QStringLiteral("nodetype")).toString();
            layer.blendMode = attributes.value(QStringLiteral("compositeop")).toString();
            layer.colorSpace = attributes.value(QStringLiteral("colorspacename")).toString();
            layer.x = attributes.value(QStringLiteral("x")).toInt();
            layer.y = attributes.value(QStringLiteral("y")).toInt();
            layer.opacity = attributes.value(QStringLiteral("opacity")).toInt();
            layer.visible = attributes.value(QStringLiteral("visible")) != QLatin1String("0");

            layers.append(layer);
        }
    }
    return {};
}

Document *parseMainDoc(QXmlStreamReader &xml)
{
    if (!xml.readNextStartElement() || xml.name() != QStringLiteral("DOC")) {
        return nullptr; // invalid file
    }

    while (xml.readNextStartElement()) {
        if (xml.name() == QStringLiteral("IMAGE")) {
            const QXmlStreamAttributes attributes = xml.attributes();

            Document *doc = new Document;
            doc->name = attributes.value(QStringLiteral("name")).toString();
            doc->colorSpace = attributes.value(QStringLiteral("colorspacename")).toString();
            doc->width = attributes.value(QStringLiteral("width")).toInt();
            doc->height = attributes.value(QStringLiteral("height")).toInt();

            // parse layers
            if (xml.readNextStartElement()) {
                if (xml.name() == QStringLiteral("layers")) {
                    doc->layers = parseLayers(xml);
                }
            }

            if (xml.readNextStartElement()) {
                if (xml.name() == QStringLiteral("ProjectionBackgroundColor")) {
                    const QXmlStreamAttributes attributes = xml.attributes();
                    doc->backgroundColor = attributes.value(QStringLiteral("ColorData")).toString();
                }
            }

            return doc;
        }
    }

    return nullptr;
}

QImage decodeLayer(const QByteArray &layerData, int canvasWidth, int canvasHeight, int layerX, int layerY, QRgb defaultColor)
{
    QImage image(canvasWidth, canvasHeight, QImage::Format_ARGB32);
    image.fill(defaultColor);

    int pos = 0;
    auto nextLine = [&]() {
        const int end = layerData.indexOf('\n', pos);
        const QByteArray line = layerData.mid(pos, end - pos);
        pos = end + 1;
        return line;
    };

    nextLine();
    const int tileWidth = nextLine().mid(10).toInt();
    const int tileHeight = nextLine().mid(11).toInt();
    const int pixelSize = nextLine().mid(10).toInt();
    const int tileCount = nextLine().mid(5).toInt();

    const int pixelsPerTile = tileWidth * tileHeight;
    const int bytesPerTile = pixelsPerTile * 4;

    for (int tile = 0; tile < tileCount; ++tile) {
        const QList<QByteArray> tileInfo = nextLine().split(',');
        const int tileX = tileInfo[0].toInt();
        const int tileY = tileInfo[1].toInt();
        const int blockSize = tileInfo[3].toInt();

        const quint8 isCompressed = quint8(layerData[pos]);
        const quint8 *payload = reinterpret_cast<const quint8 *>(layerData.constData()) + pos + 1;
        pos += blockSize;

        QByteArray pixels(bytesPerTile, 0);
        if (isCompressed == 0) {
            // File is somehow not compressed
            std::memcpy(pixels.data(), payload, bytesPerTile);
        } else {
            QByteArray planar(bytesPerTile, 0);
            lzfExpand(payload, blockSize - 1, reinterpret_cast<quint8 *>(planar.data()));

            for (int pixel = 0; pixel < pixelsPerTile; ++pixel) {
                for (int channel = 0; channel < 4; ++channel) {
                    pixels[pixel * 4 + channel] = planar[channel * pixelsPerTile + pixel];
                }
            }
        }

        for (int row = 0; row < tileHeight; ++row) {
            for (int col = 0; col < tileWidth; ++col) {
                const int x = layerX + tileX + col;
                const int y = layerY + tileY + row;
                if (x < 0 || y < 0 || x >= canvasWidth || y >= canvasHeight) {
                    continue;
                }
                const quint8 *p = reinterpret_cast<const quint8 *>(pixels.constData()) + (row * tileWidth + col) * 4;
                image.setPixel(x, y, qRgba(p[2], p[1], p[0], p[3]));
            }
        }
    }

    return image;
}

KrzHandler::KrzHandler()
{
}

bool KrzHandler::canRead() const
{
    if (canRead(device())) {
        setFormat("krz");
        return true;
    }
    return false;
}

bool KrzHandler::read(QImage *image)
{
    Q_UNUSED(image);

    KZip zip(device());
    if (!zip.open(QIODevice::ReadOnly)) {
        return false;
    }

    // reading the image
    const KArchiveEntry *entry = zip.directory()->entry(QStringLiteral("maindoc.xml"));
    if (!entry || !entry->isFile()) {
        return false;
    }

    const KZipFileEntry *fileZipEntry = static_cast<const KZipFileEntry *>(entry);
    QXmlStreamReader xml(fileZipEntry->data());
    std::unique_ptr<Document> doc(parseMainDoc(xml));

    if (!doc) {
        return false;
    }

    const KArchiveEntry *mainFolder = zip.directory()->entry(doc->name);
    if (!mainFolder || !mainFolder->isDirectory()) {
        qCCritical(LOG_KRZPLUGIN) << "No main Folder in the file. File may be corrupt.";
        return false;
    }

    const KArchiveEntry *layersFolder = static_cast<const KArchiveDirectory *>(mainFolder)->entry(QStringLiteral("layers"));
    if (!layersFolder || !layersFolder->isDirectory()) {
        qCCritical(LOG_KRZPLUGIN) << "No layers Folder present. File may be corrupt.";
        return false;
    }

    QImage canvas(doc->width, doc->height, QImage::Format_RGBA64_Premultiplied);
    if (canvas.isNull()) {
        return false;
    }
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);

    for (int i = doc->layers.length() - 1; i >= 0; --i) {
        if (doc->layers[i].layerType == QStringLiteral("grouplayer")) {
            continue;
        }

        if (!doc->layers[i].visible) {
            continue;
        }

        const KArchiveEntry *layer = static_cast<const KArchiveDirectory *>(layersFolder)->entry(doc->layers[i].fileName);
        if (!layer) {
            qCWarning(LOG_KRZPLUGIN) << doc->layers[i].fileName << "not found, skipping.";
            continue;
        }

        const KZipFileEntry *zipLayer = static_cast<const KZipFileEntry *>(layer);
        if (!zipLayer) {
            qCWarning(LOG_KRZPLUGIN) << doc->layers[i].fileName << "is not counted as an entry in the zip archive.";
            return false;
        }

        QRgb defaultColor = qRgba(0, 0, 0, 0);
        const KArchiveEntry *defaultPixel =
            static_cast<const KArchiveDirectory *>(layersFolder)->entry(doc->layers[i].fileName + QStringLiteral(".defaultpixel"));
        if (defaultPixel) {
            const QByteArray defaultPixelData = static_cast<const KZipFileEntry *>(defaultPixel)->data();
            if (defaultPixelData.size() == 4) {
                defaultColor = qRgba(quint8(defaultPixelData[2]), quint8(defaultPixelData[1]), quint8(defaultPixelData[0]), quint8(defaultPixelData[3]));
            } else {
                qCWarning(LOG_KRZPLUGIN) << "Default pixel data is bigger than 4 bytes";
            }
        } else {
            qCWarning(LOG_KRZPLUGIN) << "Default pixel file not found";
        }

        QImage layerImage = decodeLayer(zipLayer->data(), doc->width, doc->height, doc->layers[i].x, doc->layers[i].y, defaultColor);
        painter.setOpacity(doc->layers[i].opacity / 255.0);
        painter.setCompositionMode(layerCompositionMode(doc->layers[i].blendMode));
        painter.drawImage(0, 0, layerImage);
    }

    QImage result = canvas.convertToFormat(QImage::Format_ARGB32);
    const KArchiveEntry *annotationsFolder = static_cast<const KArchiveDirectory *>(mainFolder)->entry(QStringLiteral("annotations"));
    if (annotationsFolder) {
        const KArchiveEntry *iccFile = static_cast<const KArchiveDirectory *>(annotationsFolder)->entry(QStringLiteral("icc"));
        if (iccFile) {
            const QByteArray iccData = static_cast<const KZipFileEntry *>(iccFile)->data();
            if (!iccData.isEmpty()) {
                const QColorSpace colorSpace = QColorSpace::fromIccProfile(iccData);
                if (colorSpace.isValid()) {
                    result.setColorSpace(colorSpace);
                }
            }
        }
    }

    *image = result;

    return true;
}

bool KrzHandler::canRead(QIODevice *device)
{
    if (!device) {
        qCWarning(LOG_KRZPLUGIN) << "KrzHandler::canRead() called with no device";
        return false;
    }
    if (device->isSequential()) {
        return false;
    }

    auto head = device->peek(100);
    if (!head.startsWith(QByteArrayView("PK"))) {
        return false;
    }
    return head.contains(KRZ_MAGIC);
}

QImageIOPlugin::Capabilities KrzPlugin::capabilities(QIODevice *device, const QByteArray &format) const
{
    if (format == "krz") {
        return Capabilities(CanRead);
    }
    if (!format.isEmpty()) {
        return {};
    }
    if (!device->isOpen()) {
        return {};
    }

    Capabilities cap;
    if (device->isReadable() && KrzHandler::canRead(device)) {
        cap |= CanRead;
    }
    return cap;
}

QImageIOHandler *KrzPlugin::create(QIODevice *device, const QByteArray &format) const
{
    QImageIOHandler *handler = new KrzHandler;
    handler->setDevice(device);
    handler->setFormat(format);
    return handler;
}

#include "moc_krz_p.cpp"
