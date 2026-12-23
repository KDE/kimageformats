/*
    This file is part of the KDE project
    SPDX-FileCopyrightText: 2026 Alex Huber <dev.flu7x@gmail.com>

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#include "krz_p.h"
#include "util_p.h"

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

bool lzfExpand(const quint8 *in, const int inSize, quint8 *out, const int outSize)
{
    if (!in || !out || inSize < 0 || outSize < 0) {
        return false;
    }

    const quint8 *const inEnd = in + inSize;
    quint8 *const outStart = out;
    quint8 *const outEnd = out + outSize;
    while (in < inEnd) {
        const quint32 control = *in++;

        if (control < 32) {
            const int count = control + 1;
            if (inEnd - in < count || outEnd - out < count) {
                return false;
            }
            std::memcpy(out, in, count);
            in += count;
            out += count;
        } else {
            int count = control >> 5;
            if (count == 7) {
                if (in >= inEnd) {
                    return false;
                }
                count += *in++;
            }
            count += 2;
            const int distance = ((control & 0x1f) << 8) + *in++ + 1;

            if (out - outStart < distance || outEnd - out < count) {
                return false;
            }

            for (int i = 0; i < count; ++i) {
                out[i] = out[i - distance];
            }
            out += count;
        }
    }
    return true;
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
        {QStringLiteral("normal"),           QPainter::CompositionMode_SourceOver},
        {QStringLiteral("add"),              QPainter::CompositionMode_Plus},
        {QStringLiteral("burn"),             QPainter::CompositionMode_ColorBurn},
        {QStringLiteral("color"),            QPainter::CompositionMode_SourceOver},
        {QStringLiteral("dodge"),            QPainter::CompositionMode_ColorDodge},
        {QStringLiteral("darken"),           QPainter::CompositionMode_Darken},
        {QStringLiteral("divide"),           QPainter::CompositionMode_SourceOver},
        {QStringLiteral("erase"),            QPainter::CompositionMode_DestinationOut},
        {QStringLiteral("lighten"),          QPainter::CompositionMode_Lighten},
        {QStringLiteral("luminize"),         QPainter::CompositionMode_SourceOver},
        {QStringLiteral("multiply"),         QPainter::CompositionMode_Multiply},
        {QStringLiteral("overlay"),          QPainter::CompositionMode_Overlay},
        {QStringLiteral("saturation"),       QPainter::CompositionMode_SourceOver},
        {QStringLiteral("screen"),           QPainter::CompositionMode_Screen},
        {QStringLiteral("soft_light_svg"),   QPainter::CompositionMode_SoftLight},
        {QStringLiteral("transparencymask"), QPainter::CompositionMode_DestinationIn}
    };
    // clang-format on

    return table[compositeop];
}

/**
 * Every <layers> element is treated as a group of layers and masks
 */
struct Mask;
struct Layer;
struct Group {
    QList<Layer> layers = {};
    QList<Mask> masks = {};
};

struct Mask {
    QString fileName;
    QString maskType;
    int x = 0;
    int y = 0;
    bool visible = true;
};

struct Layer {
    QString fileName;
    QString layerType;
    QString blendMode;
    QString colorSpace;
    int x = 0;
    int y = 0;
    int opacity = 255;
    bool visible = true;
    QList<Mask> masks = {};
    Group childLayers = {}; // if Layer is a group
};

struct Document {
    QString name;
    QString colorSpace;
    QString backgroundColor;
    int width = 0;
    int height = 0;
    Group mainGroup;
};

Layer parseLayer(const QXmlStreamAttributes &attributes)
{
    Layer layer;
    layer.fileName = attributes.value(QStringLiteral("filename")).toString();
    layer.layerType = attributes.value(QStringLiteral("nodetype")).toString();
    layer.blendMode = attributes.value(QStringLiteral("compositeop")).toString();
    layer.colorSpace = attributes.value(QStringLiteral("colorspacename")).toString();
    layer.x = attributes.value(QStringLiteral("x")).toInt();
    layer.y = attributes.value(QStringLiteral("y")).toInt();
    layer.opacity = attributes.value(QStringLiteral("opacity")).toInt();
    layer.visible = attributes.value(QStringLiteral("visible")) != QLatin1String("0");

    return layer;
}

Mask parseMask(const QXmlStreamAttributes &attributes)
{
    Mask mask;
    mask.fileName = attributes.value(QStringLiteral("filename")).toString() + QStringLiteral(".pixelselection");
    mask.maskType = attributes.value(QStringLiteral("nodetype")).toString();
    mask.x = attributes.value(QStringLiteral("x")).toInt();
    mask.y = attributes.value(QStringLiteral("y")).toInt();
    mask.visible = attributes.value(QStringLiteral("visible")) != QLatin1String("0");

    return mask;
}

Group parseLayers(QXmlStreamReader &xml)
{
    Group group;
    int currentLayer = -1;

    while (!xml.atEnd()) {
        auto tokenType = xml.readNext();
        if (xml.isWhitespace()) {
            // xml reader often picks up the newline character before the next xml tag
            continue;
        }

        if (xml.name() == QStringLiteral("layers") && tokenType == QXmlStreamReader::EndElement) {
            return group;
        } else if (xml.name() == QStringLiteral("layers") && tokenType == QXmlStreamReader::StartElement) {
            const Group childLayers = parseLayers(xml);
            if (currentLayer >= 0) {
                group.layers[currentLayer].childLayers = childLayers;
            }
        } else if (xml.name() == QStringLiteral("layer") && tokenType == QXmlStreamReader::StartElement) {
            const Layer layer = parseLayer(xml.attributes());
            group.layers.append(layer);
            currentLayer = group.layers.length() - 1;
        } else if (xml.name() == QStringLiteral("masks") && tokenType == QXmlStreamReader::StartElement) {
            // masks belong to a layer, loop until the end of the element, append to a layer
            while (!xml.atEnd()) {
                tokenType = xml.readNext();
                if (xml.name() == QStringLiteral("masks") && tokenType == QXmlStreamReader::EndElement) {
                    break;
                }
                if (xml.name() == QStringLiteral("mask") && tokenType == QXmlStreamReader::StartElement) {
                    const Mask mask = parseMask(xml.attributes());
                    group.layers[currentLayer].masks.append(mask);
                }
            }
        } else if (xml.name() == QStringLiteral("mask") && tokenType == QXmlStreamReader::StartElement) {
            // masks belong to a group, can just be appended to it
            const Mask mask = parseMask(xml.attributes());
            group.masks.append(mask);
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

            if (doc->width > KIF_LARGE_IMAGE_PIXEL_LIMIT || doc->height > KIF_LARGE_IMAGE_PIXEL_LIMIT) {
                qCCritical(LOG_KRZPLUGIN) << "Image exceeds maximum proportions.";
                return nullptr;
            }

            // parse layers
            if (xml.readNextStartElement()) {
                if (xml.name() == QStringLiteral("layers")) {
                    doc->mainGroup = parseLayers(xml);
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

/**
 * Callback params:
 * tile x position
 * tile y position
 * tile width
 * tile height
 * data to write to
 */
void readTiles(const QByteArray &data, const int expectedPixelSize, const std::function<void(int, int, int, int, const QByteArray &)> callback)
{
    int pos = 0;
    auto nextLine = [&]() {
        const int end = data.indexOf('\n', pos);
        const QByteArray line = data.mid(pos, end - pos);
        pos = end + 1;
        return line;
    };

    nextLine();
    const int tileWidth = nextLine().mid(10).toInt();
    const int tileHeight = nextLine().mid(11).toInt();
    const int pixelSize = nextLine().mid(10).toInt();
    const int tileCount = nextLine().mid(5).toInt();

    if (tileWidth <= 0 || tileHeight <= 0 || pixelSize <= 0) {
        return;
    }

    if (tileWidth > INT_MAX / tileHeight) {
        return;
    }

    if (pixelSize != expectedPixelSize) {
        return;
    }

    const int pixelsPerTile = tileWidth * tileHeight;
    const int bytesPerTile = pixelsPerTile * 4;

    if (pixelsPerTile > INT_MAX / 4) {
        return;
    }

    for (int tile = 0; tile < tileCount; ++tile) {
        const QList<QByteArray> tileInfo = nextLine().split(',');
        if (tileInfo.size() < 4) {
            return;
        }

        const int tileX = tileInfo[0].toInt();
        const int tileY = tileInfo[1].toInt();
        const int blockSize = tileInfo[3].toInt();
        if (blockSize <= 0 || pos < 0 || blockSize > data.size() - pos) {
            return;
        }

        const quint8 isCompressed = quint8(data[pos]);
        const quint8 *payload = reinterpret_cast<const quint8 *>(data.constData()) + pos + 1;
        pos += blockSize;

        QByteArray pixels(bytesPerTile, 0);
        if (isCompressed == 0) {
            // File is somehow not compressed
            if (blockSize - 1 < bytesPerTile) {
                return;
            }

            std::memcpy(pixels.data(), payload, bytesPerTile);
        } else {
            QByteArray planar(bytesPerTile, 0);
            if (!lzfExpand(payload, blockSize - 1, reinterpret_cast<quint8 *>(planar.data()), planar.size())) {
                return;
            }

            for (int pixel = 0; pixel < pixelsPerTile; ++pixel) {
                for (int channel = 0; channel < pixelSize; ++channel) {
                    pixels[pixel * pixelSize + channel] = planar[channel * pixelsPerTile + pixel];
                }
            }
        }
        callback(tileX, tileY, tileWidth, tileHeight, pixels);
    }
}

QImage decodeLayer(const QByteArray &layerData, int canvasWidth, int canvasHeight, int layerX, int layerY, QRgb defaultColor)
{
    QImage image(canvasWidth, canvasHeight, QImage::Format_ARGB32);
    image.fill(defaultColor);

    readTiles(layerData, 4, [&](int tileX, int tileY, int tileWidth, int tileHeight, const QByteArray &pixels) {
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
    });

    return image;
}

QImage decodeMask(const QByteArray &maskData, int canvasWidth, int canvasHeight, int layerX, int layerY, quint8 defaultColor)
{
    QImage mask(canvasWidth, canvasHeight, QImage::Format_Alpha8);
    mask.fill(defaultColor);

    readTiles(maskData, 1, [&](int tileX, int tileY, int tileWidth, int tileHeight, const QByteArray &pixels) {
        for (int row = 0; row < tileHeight; ++row) {
            for (int col = 0; col < tileWidth; ++col) {
                const int x = layerX + tileX + col;
                const int y = layerY + tileY + row;
                if (x < 0 || y < 0 || x >= canvasWidth || y >= canvasHeight) {
                    continue;
                }
                mask.scanLine(y)[x] = pixels[row * tileWidth + col];
            }
        }
    });

    mask.save(QStringLiteral("/tmp/mask.png"));

    return mask;
}

QByteArray extractDataFromLayerFile(const QString &fileName, const KArchiveDirectory *layersFolder, QByteArray &defaultPixelData)
{
    const KArchiveEntry *layer = static_cast<const KArchiveDirectory *>(layersFolder)->entry(fileName);
    if (!layer) {
        qCWarning(LOG_KRZPLUGIN) << "Layers folder could not be found, file may be corrupt";
        return {};
    }
    const KZipFileEntry *zipLayer = static_cast<const KZipFileEntry *>(layer);
    if (!zipLayer) {
        qCWarning(LOG_KRZPLUGIN) << fileName << "is not counted as an entry in the zip archive.";
        return {};
    }

    const KArchiveEntry *defaultPixel = layersFolder->entry(fileName + QStringLiteral(".defaultpixel"));
    if (!defaultPixel) {
        qCWarning(LOG_KRZPLUGIN) << ".defaultpixel entry could not be found for:" << fileName << ", file may be corrupt";
        defaultPixelData.clear();
    }
    const KZipFileEntry *defaultPixelFile = static_cast<const KZipFileEntry *>(defaultPixel);
    if (!defaultPixelFile) {
        qCWarning(LOG_KRZPLUGIN) << fileName << ".defaultpixel is not counted as an entry in the zip archive.";
        defaultPixelData.clear();
    }

    defaultPixelData = defaultPixelFile->data();
    return zipLayer->data();
}

bool drawGroup(QPainter &painter, const Group &group, const KArchiveDirectory *layersFolder, bool isSubLayer = false);
bool drawMasks(QPainter &painter, const QList<Mask> &masks, const KArchiveDirectory *layersFolder);

bool drawLayers(QPainter &painter, const QList<Layer> &layers, const KArchiveDirectory *layersFolder)
{
    int width = painter.device()->width();
    int height = painter.device()->height();

    for (int i = layers.length() - 1; i >= 0; --i) {
        const Layer &currentLayer = layers[i];

        if (!currentLayer.visible) {
            continue;
        }

        // A group can only have masks. If a layer has anything at all in childlayers, it has childlayers
        bool hasSubLayers = (!currentLayer.childLayers.layers.isEmpty() || !currentLayer.childLayers.masks.isEmpty());
        if (hasSubLayers) {
            QImage groupImage(width, height, QImage::Format_RGBA64_Premultiplied);
            if (groupImage.isNull()) {
                qCCritical(LOG_KRZPLUGIN) << "Problem constructing groupImage in drawLayers: isNull() is true";
                return false;
            }
            groupImage.fill(Qt::transparent);
            {
                QPainter groupPainter(&groupImage);
                if (!drawGroup(groupPainter, currentLayer.childLayers, layersFolder)) {
                    qCCritical(LOG_KRZPLUGIN) << "Problem painting sublayers from" << currentLayer.fileName;
                    return false;
                }
            }
            painter.setOpacity(currentLayer.opacity / 255.0);
            painter.setCompositionMode(layerCompositionMode(currentLayer.blendMode));
            painter.drawImage(0, 0, groupImage);
            continue;
        }

        QImage layerImage;
        QByteArray defaultPixelData;
        const QByteArray layerFileData = extractDataFromLayerFile(currentLayer.fileName, layersFolder, defaultPixelData);
        if (layerFileData.isEmpty()) {
            qCCritical(LOG_KRZPLUGIN) << "layer file" << currentLayer.fileName << "has no data";
            return false;
        }
        if (defaultPixelData.isEmpty()) {
            qCWarning(LOG_KRZPLUGIN) << "Default pixel file is empty";
            return false;
        } else if (defaultPixelData.size() != 4) {
            qCWarning(LOG_KRZPLUGIN) << "Default pixel data for paintlayers has to be 4 bytes but is" << defaultPixelData.size() << "bytes";
            return false;
        }

        if (currentLayer.layerType == QStringLiteral("paintlayer")) {
            QRgb defaultColor = qRgba(quint8(defaultPixelData[2]), quint8(defaultPixelData[1]), quint8(defaultPixelData[0]), quint8(defaultPixelData[3]));
            layerImage = decodeLayer(layerFileData, width, height, currentLayer.x, currentLayer.y, defaultColor);
            QPainter layerPainter(&layerImage);
            if (!drawMasks(layerPainter, currentLayer.masks, layersFolder)) {
                return false;
            }
        } else {
            qCWarning(LOG_KRZPLUGIN) << "Layer types outside of groups, paintlayers and transparency masks not supported";
        }

        painter.setOpacity(currentLayer.opacity / 255.0);
        painter.setCompositionMode(layerCompositionMode(currentLayer.blendMode));
        painter.drawImage(0, 0, layerImage);
    }
    return true;
}

bool drawMasks(QPainter &painter, const QList<Mask> &masks, const KArchiveDirectory *layersFolder)
{
    int width = painter.device()->width();
    int height = painter.device()->height();

    for (int i = masks.length() - 1; i >= 0; --i) {
        const Mask &currentMask = masks[i];

        if (!currentMask.visible || currentMask.maskType == QStringLiteral("selectionmask")) {
            // selection masks or invisible masks do not change the image, safe to ignore
            continue;
        } else if (currentMask.maskType == QStringLiteral("transparencymask")) {
            QByteArray defaultPixelData;
            const QByteArray maskFileData = extractDataFromLayerFile(currentMask.fileName, layersFolder, defaultPixelData);
            if (maskFileData.isEmpty()) {
                qCCritical(LOG_KRZPLUGIN) << "mask file" << currentMask.fileName << "has no data";
                return false;
            }
            if (defaultPixelData.isEmpty()) {
                qCWarning(LOG_KRZPLUGIN) << "Default pixel file is empty";
                return false;
            } else if (defaultPixelData.size() != 1) {
                qCWarning(LOG_KRZPLUGIN) << "Default pixel data for transparency masks has to be 1 byte but is" << defaultPixelData.size() << "bytes";
                return false;
            }

            quint8 defaultValue = defaultPixelData[0];
            const QImage maskImage = decodeMask(maskFileData, width, height, currentMask.x, currentMask.y, defaultValue);

            painter.setOpacity(1.0);
            painter.setCompositionMode(layerCompositionMode(currentMask.maskType));
            painter.drawImage(0, 0, maskImage);
        }
    }

    return true;
}

bool drawGroup(QPainter &painter, const Group &group, const KArchiveDirectory *layersFolder, bool isSubLayer)
{
    if (group.layers.isEmpty() && !isSubLayer) {
        qCCritical(LOG_KRZPLUGIN) << "No layers in the file. File may be corrupt.";
        return false;
    }

    if (!drawLayers(painter, group.layers, layersFolder)) {
        return false;
    }

    if (!drawMasks(painter, group.masks, layersFolder)) {
        return false;
    }

    return true;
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

    if (!drawGroup(painter, doc->mainGroup, static_cast<const KArchiveDirectory *>(layersFolder))) {
        return false;
    }
    painter.end();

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
