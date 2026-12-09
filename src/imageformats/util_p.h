/*
    SPDX-FileCopyrightText: 2022 Albert Astals Cid <aacid@kde.org>
    SPDX-FileCopyrightText: 2022 Mirco Miranda <mircomir@outlook.com>

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#ifndef UTIL_P_H
#define UTIL_P_H

#include <limits>

#include <QByteArray>
#include <QIODevice>
#include <QImage>
#include <QImageIOHandler>
#include <QImageReader>
#include <QPixelFormat>

// Default maximum number of channels (do not exceed 256).
#ifndef KIF_MAX_IMAGE_CHANNELS
#define KIF_MAX_IMAGE_CHANNELS 60
#endif

// Default maximum width and height for the large image plugins.
#ifndef KIF_LARGE_IMAGE_PIXEL_LIMIT
#define KIF_LARGE_IMAGE_PIXEL_LIMIT 300000
#endif

// Maximum size for legacy image formats.
#define KIF_64K_IMAGE_PIXEL_LIMIT 65536

#if KIF_LARGE_IMAGE_PIXEL_LIMIT < KIF_64K_IMAGE_PIXEL_LIMIT
#undef KIF_LARGE_IMAGE_PIXEL_LIMIT
#define KIF_LARGE_IMAGE_PIXEL_LIMIT KIF_64K_IMAGE_PIXEL_LIMIT
#endif

// Image metadata keys to use in plugins (so they are consistent)
#define META_KEY_ALTITUDE "Altitude"
#define META_KEY_AUTHOR "Author"
#define META_KEY_COMMENT "Comment"
#define META_KEY_COPYRIGHT "Copyright"
#define META_KEY_CREATIONDATE "CreationDate"
#define META_KEY_DESCRIPTION "Description"
#define META_KEY_DIRECTION "Direction"
#define META_KEY_DOCUMENTNAME "DocumentName"
#define META_KEY_HOSTCOMPUTER "HostComputer"
#define META_KEY_KEYWORDS "Keywords"
#define META_KEY_LATITUDE "Latitude"
#define META_KEY_LONGITUDE "Longitude"
#define META_KEY_MODIFICATIONDATE "ModificationDate"
#define META_KEY_OWNER "Owner"
#define META_KEY_RATING "Rating"
#define META_KEY_SOFTWARE "Software"
#define META_KEY_SPEED "Speed"
#define META_KEY_TITLE "Title"
#define META_KEY_XML_GIMP "XML:org.gimp.xml"
#define META_KEY_XMP_ADOBE "XML:com.adobe.xmp"

// Shot info metadata keys
#define META_KEY_DIGITALZOOMRATIO "DigitalZoomRatio"
#define META_KEY_EXPOSUREMODE "ExposureMode"
#define META_KEY_EXPOSUREPROGRAM "ExposureProgram"
#define META_KEY_EXPOSURETIME "ExposureTime"
#define META_KEY_FLASH "Flash"
#define META_KEY_FNUMBER "FNumber"
#define META_KEY_FOCALLENGTH "FocalLength"
#define META_KEY_ISOSPEEDRATINGS "ISOSpeedRatings"
#define META_KEY_WHITEBALANCE "WhiteBalance"

// Camera info metadata keys
#define META_KEY_MANUFACTURER "Manufacturer"
#define META_KEY_MODEL "Model"
#define META_KEY_SERIALNUMBER "SerialNumber"

// Lens info metadata keys
#define META_KEY_LENS_MANUFACTURER "LensManufacturer"
#define META_KEY_LENS_MODEL "LensModel"
#define META_KEY_LENS_SERIALNUMBER "LensSerialNumber"

// The name and version of the library used (e.g. OpenEXR 3.4.2)
#define META_KEY_LIBRARY "Library"

// QList uses some extra space for stuff, hence the 32 here suggested by Thiago Macieira
static constexpr int kMaxQVectorSize = std::numeric_limits<int>::max() - 32;

/*!
 * \brief qSafeUncompress
 * A size-bounded version of qUncompress(): decompresses \a data, but
 * returns an empty array if the stream would allocate more than the
 * limit of decompressed data. qUncompress() preallocates up to the
 * 4-byte big-endian size prefix and grows the buffer to fit the
 * stream, so the declared prefix and the compressed input (which can
 * be up to about 1% larger than the output for incompressible data)
 * are kept within the limit as well (decompression bomb).
 *
 * The limit is \a maxOutputSize clamped to kMaxQVectorSize; 0 selects
 * the default limit, the maximum expansion this input can ever
 * produce (a deflate stream expands at most 1032 bytes per input
 * byte).
 *
 * \param data The compressed data, as produced by qCompress(). The
 *             maximum allowed size is the user's allocation budget
 *             (QImageReader::allocationLimit() in MiB, clamped to
 *             kMaxQVectorSize) divided by the worst-case expansion
 *             factor (1032), so that the decompressed data (and the
 *             memory allocated by qUncompress()) stays within the
 *             budget; in any case the limit is never below 256 KiB
 *             (inputs up to that size are always accepted, whatever
 *             the user's budget), and with an unlimited budget (0) it
 *             defaults to kMaxQVectorSize / 1032 (about 2 MiB).
 * \param maxOutputSize The maximum expected size of the decompressed
 *                      data; 0 selects the default limit (the maximum
 *                      expansion the input can produce, capped at
 *                      kMaxQVectorSize).
 * \return The decompressed data, or an empty array if the size of
 *         \a data exceeds the limit documented above, \a maxOutputSize
 *         is negative, \a data is shorter than the 4-byte prefix, or
 *         the declared or actual size exceeds the limit.
 */
inline QByteArray qSafeUncompress(const QByteArray &data, qint64 maxOutputSize)
{
    // The input buffer size must be small enough not to exceed the maximum
    // allocatable memory set by the user. A deflate stream expands at most
    // 1032 bytes per input byte (258 output bytes per 2-bit
    // <length-258, distance-1> symbol, RFC 1951).
    auto maxUserBytes = qMin<qint64>(qint64(QImageReader::allocationLimit()) * 1024 * 1024, kMaxQVectorSize) / 1032;
    // When 'QImageReader::allocationLimit' is 0, it means there is no memory limit.
    if (maxUserBytes < 1) {
        maxUserBytes = kMaxQVectorSize / 1032;
    }
    // In any case, I guarantee that I will function with inputs of up to 256 KiB,
    // regardless of what the user requests.
    maxUserBytes = qMax<qint64>(maxUserBytes, 256 * 1024);
    if (data.size() > maxUserBytes) {
        return {};
    }

    // Default limit (0): the maximum this input can ever produce, capped
    // at 'kMaxQVectorSize'.
    if (maxOutputSize == 0) {
        maxOutputSize = qint64(data.size()) * 1032;
    }
    maxOutputSize = qMin<qint64>(kMaxQVectorSize, maxOutputSize);

    if (maxOutputSize < 0) {
        return {};
    }

    if (data.size() < 4) {
        return {};
    }

    // qCompress() stores the uncompressed size as a 4-byte big-endian
    // prefix: read it byte by byte.
    quint32 declaredSize = 0;
    for (auto i = 0; i < 4; ++i) {
        declaredSize = (declaredSize << 8) | quint8(data[i]);
    }

    // zlib can make the compressed stream up to about 1% larger than
    // the data it compresses; small streams pay a fixed overhead,
    // hence the 64 KiB floor
    const auto maxInputSize = maxOutputSize + qMax<qint64>(maxOutputSize / 100, 64 * 1024);
    if (qint64(declaredSize) > maxOutputSize || qint64(data.size()) > maxInputSize) {
        return {};
    }

    auto out = qUncompress(data);
    if (qint64(out.size()) > maxOutputSize) {
        return {};
    }
    return out;
}

/*!
 * \brief The ImageInitToZero enum
 */
enum class ImageInitToZero {
    None, /**< Do not initialize the image. */
    All, /**< Initialize all images. */
    PremulOnly, /**< Initialize only images with premultiplied alpha. */
    FPOnly, /**< Initialize only images with floating point format. */
    FPAndPremul /**< Initialize floating point and premultiplied formats. */
};

/*!
 * \brief imageAlloc
 * Helper function to initialize framework images.
 * \param size The image size.
 * \param format The image format.
 * \param init Whether and which images should be initialized to zero.
 * \return The allocated image or a null image on error.
 */
inline QImage imageAlloc(const QSize &size, const QImage::Format &format, const ImageInitToZero &init = ImageInitToZero::None)
{
    QImage img;
    if (!QImageIOHandler::allocateImage(size, format, &img)) {
        img = QImage(); // paranoia
    }
    if (init != ImageInitToZero::None && !img.isNull()) {
        auto pixelFormat = img.pixelFormat();
        auto isFloat = pixelFormat.typeInterpretation() == QPixelFormat::FloatingPoint;
        auto isPremul = pixelFormat.premultiplied();
        if (init == ImageInitToZero::All) {
            img.fill(Qt::black);
        } else if (isFloat && (init == ImageInitToZero::FPOnly || init == ImageInitToZero::FPAndPremul)) {
            img.fill(Qt::black);
        } else if (isPremul && (init == ImageInitToZero::PremulOnly || init == ImageInitToZero::FPAndPremul)) {
            img.fill(Qt::black);
        }
    }
    return img;
}

/*!
 * \brief imageAlloc
 * Helper function to initialize framework images.
 * \param width The image width.
 * \param height The image height.
 * \param format The image format.
 * \param init Whether and which images should be initialized to zero.
 * \return The allocated image or a null image on error.
 */
inline QImage imageAlloc(qint32 width, qint32 height, const QImage::Format &format, const ImageInitToZero &init = ImageInitToZero::None)
{
    return imageAlloc(QSize(width, height), format, init);
}

/*!
 * \brief fixIndexedColorTable
 * Helper function to return a color table with the wanted size.
 *
 * A copy of the color table is truncated or padded (with transparent entries)
 * until it has exactly \a wantedSize entries, clamped to the range [2, 256].
 * A color table larger than 256 entries could crash on conversion to
 * Format_Grayscale8, Format_Mono, Format_MonoLSB or Format_Alpha8, while one
 * with fewer entries than the maximum possible pixel index would leave some
 * indexes undefined.
 * \param colorTable The color table to copy and resize.
 * \param wantedSize The wanted number of color table entries, by default 256.
 * \return The resized copy of the color table.
 */
inline QList<QRgb> fixIndexedColorTable(const QList<QRgb> &colorTable, qint32 wantedSize = 256)
{
    QList<QRgb> list = colorTable;

    // color table larger than 256 items could crash on conversion to
    // Format_Grayscale8, Format_Mono, Format_MonoLSB, Format_Alpha8
    wantedSize = qBound(2, wantedSize, 256);

    if (list.size() == wantedSize) {
        return list;
    }

    // ensure that it is no larger than required
    if (list.size() > wantedSize) {
        list.resize(wantedSize);
    }

    // ensure that it is no smaller than required
    while (list.size() < wantedSize) {
        list << QRgb();
    }

    return list;
}

/*!
 * \brief truncTo8BitColorTable
 * Helper function to limit a color table to 256 entries.
 *
 * A copy of the color table is returned, truncated to 256 entries if it has
 * more. Color tables with more than 256 entries could crash on conversion to
 * Format_Grayscale8, Format_Mono, Format_MonoLSB or Format_Alpha8, and indexes
 * beyond 255 cannot be stored in an 8-bit indexed pixel format. Color tables
 * with at most 256 entries are returned unchanged.
 * \param colorTable The color table to copy.
 * \return A copy of the color table limited to 256 entries.
 */
inline QList<QRgb> truncTo8BitColorTable(const QList<QRgb> &colorTable)
{
    return (fixIndexedColorTable(colorTable, colorTable.size()));
}

/*!
 * \brief checkImageSize
 * Helper function to make sure the image size does not exceed the limit set in Qt.
 * \param width The image width.
 * \param height The image height.
 * \param bytesPerPixel The number of bytes for each pixel of the image.
 * \return True if the limit is respected, false otherwise.
 */
inline bool checkImageSize(qint32 width, qint32 height, qint32 bytesPerPixel)
{
    size_t maxBytes = size_t(QImageReader::allocationLimit()) * 1024 * 1024;
    if (maxBytes == 0) {
        return true;
    }
    size_t bytes = size_t(width) * height * bytesPerPixel;
    return bytes <= maxBytes;
}

/*!
 * \brief checkImageSize
 * Helper function to make sure the image size does not exceed the limit set in Qt.
 * \param size The image size.
 * \param bytesPerPixel The number of bytes for each pixel of the image.
 * \return True if the limit is respected, false otherwise.
 */
inline bool checkImageSize(const QSize &size, qint32 bytesPerPixel)
{
    return checkImageSize(size.width(), size.height(), bytesPerPixel);
}

/*!
 * \brief qRoundOrZero_T
 * In images, many float values ​​can only be positive (e.g., resolution). This function calculates
 * the roundness of the passed value, returning 0 if the value is negative or invalid.
 * \return 0 when \a d is negative, NaN, Inf or std::numeric_limits<TI>::max(). Otherwise the qRound of \a d.
 */
template<class TI, class SF> // SF = source FP, TI = target INT
TI qRoundOrZero_T(SF d, bool *ok = nullptr)
{
    bool tmp = false;
    if (ok == nullptr) {
        ok = &tmp;
    }

    // checks for undefined behavior
    if (qIsNaN(d) || qIsInf(d) || d < SF()) {
        *ok = false;
    } else {
        *ok = d < SF(std::numeric_limits<TI>::max());
    }
    return *ok ? qRound(d) : 0;
}

inline qint32 qRoundOrZero(double d, bool *ok = nullptr)
{
    return qRoundOrZero_T<qint32>(d, ok);
}
inline qint32 qRoundOrZero(float d, bool *ok = nullptr)
{
    return qRoundOrZero_T<qint32>(d, ok);
}

/*!
 * \brief dpi2ppm
 * Converts a value from DPI to PPM.
 * \return \a dpi converted to pixel per meter.
 */
inline qint32 dpi2ppm(double dpi, bool *ok = nullptr)
{
    return qRoundOrZero(dpi / double(25.4) * double(1000), ok);
}
inline qint32 dpi2ppm(float dpi, bool *ok = nullptr)
{
    return qRoundOrZero(dpi / float(25.4) * float(1000), ok);
}
inline qint32 dpi2ppm(quint16 dpi, bool *ok = nullptr)
{
    return qRoundOrZero(dpi / double(25.4) * double(1000), ok);
}

/*!
 * \brief ppm2dpi
 * Converts a value from PPM to DPI.
 * \return \a ppm converted to dot per inch.
 */
template<class TF, class SI> // SI = source INT, TF = target FP
TF ppm2dpi_T(SI ppm, bool *ok = nullptr)
{
    if (ok) {
        *ok = ppm > 0;
    }
    return ppm > 0 ? ppm * TF(25.4) / TF(1000) : TF();
}

inline double dppm2dpi(qint32 ppm, bool *ok = nullptr)
{
    return ppm2dpi_T<double>(ppm, ok);
}
inline float fppm2dpi(qint32 ppm, bool *ok = nullptr)
{
    return ppm2dpi_T<float>(ppm, ok);
}

/*!
 * \brief deviceRead
 * A function for reading from devices.
 *
 * Similar to QIODevice::read(qint64) but limits the initial memory allocation. Useful for reading corrupted streams.
 * \param d The device.
 * \param maxSize The maximum size to read.
 * \return The byte array read.
 */
inline QByteArray deviceRead(QIODevice *d, qint64 maxSize)
{
    if (d == nullptr) {
        return {};
    }

    const qint64 blockSize = 1024 * 1024;
    auto devSize = d->isSequential() ? qint64() : d->size();

    if (devSize > 0) {
        // random access device
        maxSize = std::min(maxSize, devSize - d->pos());
        return d->read(maxSize);
    } else if (maxSize < blockSize) {
        // small read
        return d->read(maxSize);
    }

    // sequential device
    QByteArray ba;
    while (ba.size() < maxSize) {
        auto toRead = std::min(blockSize, maxSize - ba.size());
        if (toRead + ba.size() > QByteArray::maxSize()) {
            break;
        }
        auto tmp = d->read(toRead);
        if (tmp.isEmpty()) {
            break;
        }
        ba.append(tmp);
    }

    return ba;
}

#endif // UTIL_P_H
