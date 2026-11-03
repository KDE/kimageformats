/*
    High Efficiency Image File Format (HEIF) support for QImage.

    SPDX-FileCopyrightText: 2020 Sirius Bakke <sirius@bakke.co>
    SPDX-FileCopyrightText: 2021 Daniel Novomesky <dnovomesky@gmail.com>

    SPDX-License-Identifier: LGPL-2.0-or-later
*/

#ifndef KIMG_HEIF_P_H
#define KIMG_HEIF_P_H

#include <QByteArray>
#include <QImage>
#include <QImageIOPlugin>
#include <libheif/heif.h>
#include <memory>
#include <optional>

class HEIFHandler_Initializer
{
public:
    HEIFHandler_Initializer();
    ~HEIFHandler_Initializer();

    bool m_heif_decoder_available;
    bool m_heif_encoder_available;
    bool m_hej2_decoder_available;
    bool m_hej2_encoder_available;
    bool m_avci_decoder_available;
    bool m_avci_encoder_available;
    bool m_jpeg_decoder_available;
};

class HEIFHandler : public QImageIOHandler
{
public:
    HEIFHandler();

    bool canRead() const override;
    bool read(QImage *image) override;
    bool write(const QImage &image) override;

    QVariant option(ImageOption option) const override;
    void setOption(ImageOption option, const QVariant &value) override;
    bool supportsOption(ImageOption option) const override;

    static bool isHeifDecoderAvailable();
    static bool isHeifEncoderAvailable();
    static bool isHej2DecoderAvailable();
    static bool isHej2EncoderAvailable();
    static bool isAVCIDecoderAvailable();
    static bool isAVCIEncoderAvailable();
    static bool isJPEGDecoderAvailable();

    static bool isSupportedBMFFType(const QByteArray &header);
    static bool isSupportedHEJ2(const QByteArray &header);
    static bool isSupportedAVCI(const QByteArray &header);
    static bool isSupportedJPEG(const QByteArray &header);

private:
    template<auto fn>
    struct HeifDeleter {
        template<typename T>
        constexpr void operator()(T *arg) const
        {
            fn(arg);
        }
    };

    using HeifContextPtr = std::unique_ptr<heif_context, HeifDeleter<heif_context_free>>;
    using HeifDecodingOptionsPtr = std::unique_ptr<heif_decoding_options, HeifDeleter<heif_decoding_options_free>>;
    using HeifEncoderPtr = std::unique_ptr<heif_encoder, HeifDeleter<heif_encoder_release>>;
    using HeifEncodingOptionsPtr = std::unique_ptr<heif_encoding_options, HeifDeleter<heif_encoding_options_free>>;
    using HeifImagePtr = std::unique_ptr<heif_image, HeifDeleter<heif_image_release>>;
    using HeifImageHandlePtr = std::unique_ptr<heif_image_handle, HeifDeleter<heif_image_handle_release>>;
    using HeifColorProfileNCLXPtr = std::unique_ptr<heif_color_profile_nclx, HeifDeleter<heif_nclx_color_profile_free>>;

    bool ensureParsed() const;
    bool ensureDecoder();

    enum ParseHeicState {
        ParseHeicError = -1,
        ParseHeicNotParsed = 0,
        ParseHeicSuccess = 1,
    };

    ParseHeicState m_parseState;
    int m_quality;
    QImage m_current_image;
    quint16 m_orientation;

    /*!
     * \brief exifOrientation
     * Reads the transform_mirror and transform_rotation_ccw properties and converts them to an EXIF orientation for Qt to apply.
     * \return orientation for Qt to apply, otherwise \c std::nullopt if libheif should handle transformation.
     */
    std::optional<quint16> exifOrientation(const heif_image_handle *handle, const heif_context *ctx) const;

    /*!
     * \brief cropRect
     * Reads the crop information and converts it to a QRect.
     * \return crop rect, otherwise an invalid QRect if there's no crop.
     */
    QRect cropRect(const heif_image_handle *handle, const heif_context *ctx, const QSize &size) const;

    static const HEIFHandler_Initializer &initOnce_HeifLib();
};

class HEIFPlugin : public QImageIOPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "org.qt-project.Qt.QImageIOHandlerFactoryInterface" FILE "heif.json")

public:
    Capabilities capabilities(QIODevice *device, const QByteArray &format) const override;
    QImageIOHandler *create(QIODevice *device, const QByteArray &format = QByteArray()) const override;
};

#endif // KIMG_HEIF_P_H
