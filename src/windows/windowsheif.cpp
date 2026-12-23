// SPDX-License-Identifier: GPL-2.0-or-later

#include "windowsheif.h"

#include <QBuffer>
#include <QColorSpace>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QScopeGuard>
#include <QImageWriter>
#include <QTemporaryFile>
#include <QtEndian>

#include <libexif/exif-data.h>
#include <libheif/heif.h>
#include <libheif/heif_properties.h>

#include <cstdlib>
#include <memory>

namespace
{
// Retain only capture time and, when necessary, orientation. Do not transfer
// GPS, thumbnails, maker notes or the original image's colour space tags.
QByteArray photoExif(const heif_context *context, const heif_image_handle *primary)
{
    heif_item_id id;
    if (heif_image_handle_get_list_of_metadata_block_IDs(primary, "Exif", &id, 1) != 1) {
        return {};
    }
    const auto size = heif_image_handle_get_metadata_size(primary, id);
    if (size < 12 || size > 16 * 1024 * 1024) {
        return {};
    }
    QByteArray block(size, Qt::Uninitialized);
    if (heif_image_handle_get_metadata(primary, id, block.data()).code != heif_error_Ok) {
        return {};
    }
    // The first four bytes give the TIFF offset relative to the end of that field.
    const auto offset = qFromBigEndian<quint32>(block.constData());
    if (offset > size - 12) {
        return {};
    }
    block.remove(0, 4 + offset);
    block.prepend("Exif\0\0", 6);
    using Exif = std::unique_ptr<ExifData, decltype(&exif_data_unref)>;
    const Exif input(exif_data_new_from_data(reinterpret_cast<const unsigned char *>(block.constData()), block.size()), exif_data_unref);
    const Exif output(exif_data_new(), exif_data_unref);
    if (!input || !output) {
        return {};
    }
    exif_data_set_byte_order(output.get(), exif_data_get_byte_order(input.get()));
    const auto transfer = [&](ExifIfd ifd, ExifTag tag, ExifFormat format) {
        ExifEntry *entry = exif_content_get_entry(input->ifd[ifd], tag);
        if (entry && entry->format == format && entry->size > 0 && entry->size <= 64) {
            exif_entry_ref(entry);
            exif_content_remove_entry(input->ifd[ifd], entry);
            exif_content_add_entry(output->ifd[ifd], entry);
            exif_entry_unref(entry);
        }
    };
    for (auto tag : {EXIF_TAG_DATE_TIME_ORIGINAL, EXIF_TAG_OFFSET_TIME_ORIGINAL, EXIF_TAG_SUB_SEC_TIME_ORIGINAL}) {
        transfer(EXIF_IFD_EXIF, tag, EXIF_FORMAT_ASCII);
    }
    // libheif has already applied the primary item's irot/imir properties.
    const auto item = heif_image_handle_get_item_id(primary);
    if (!heif_item_get_properties_of_type(context, item, heif_item_property_type_transform_rotation, nullptr, 0)
        && !heif_item_get_properties_of_type(context, item, heif_item_property_type_transform_mirror, nullptr, 0)) {
        transfer(EXIF_IFD_0, EXIF_TAG_ORIENTATION, EXIF_FORMAT_SHORT);
    }
    if (!output->ifd[EXIF_IFD_0]->count && !output->ifd[EXIF_IFD_EXIF]->count) {
        return {};
    }
    unsigned char *bytes = nullptr;
    unsigned int length = 0;
    exif_data_save_data(output.get(), &bytes, &length);
    const QByteArray exif(reinterpret_cast<const char *>(bytes), length);
    std::free(bytes);
    return exif;
}

QColorSpace sourceColorSpace(const heif_image_handle *primary)
{
    const auto size = heif_image_handle_get_raw_color_profile_size(primary);
    if (size > 0 && size <= 16 * 1024 * 1024) {
        QByteArray bytes(size, Qt::Uninitialized);
        if (heif_image_handle_get_raw_color_profile(primary, bytes.data()).code == heif_error_Ok) {
            const auto icc = QColorSpace::fromIccProfile(bytes);
            if (icc.isValid()) {
                return icc;
            }
        }
    }

    heif_color_profile_nclx *nclx = nullptr;
    if (heif_image_handle_get_nclx_color_profile(primary, &nclx).code == heif_error_Ok) {
        const auto release = qScopeGuard([nclx] { heif_nclx_color_profile_free(nclx); });
        if (nclx->color_primaries == heif_color_primaries_SMPTE_EG_432_1) {
            return QColorSpace::DisplayP3;
        }
        if (nclx->color_primaries == heif_color_primaries_ITU_R_BT_2020_2_and_2100_0) {
            if (nclx->transfer_characteristics == heif_transfer_characteristic_ITU_R_BT_2100_0_PQ) {
                return QColorSpace::Bt2100Pq;
            }
            if (nclx->transfer_characteristics == heif_transfer_characteristic_ITU_R_BT_2100_0_HLG) {
                return QColorSpace::Bt2100Hlg;
            }
            return QColorSpace::Bt2020;
        }
    }
    return QColorSpace::SRgb;
}

QByteArray encode(const QByteArray &source)
{
    const std::unique_ptr<heif_context, decltype(&heif_context_free)> context(heif_context_alloc(), heif_context_free);
    if (!context) {
        return {};
    }
    // Bound this decoder only. A 45 MP 10-bit photo would exceed Qt's
    // process-wide 256 MiB image limit if first expanded to RGBA64.
    heif_context_get_security_limits(context.get())->max_image_size_pixels = 128'000'000;
    heif_image_handle *primary = nullptr;
    if (heif_context_read_from_memory_without_copy(context.get(), source.constData(), source.size(), nullptr).code != heif_error_Ok
        || heif_context_get_primary_image_handle(context.get(), &primary).code != heif_error_Ok) {
        return {};
    }
    const auto releaseHandle = qScopeGuard([primary] { heif_image_handle_release(primary); });
    heif_image *image = nullptr;
    if (heif_decode_image(primary, &image, heif_colorspace_RGB, heif_chroma_interleaved_RGB, nullptr).code != heif_error_Ok) {
        return {};
    }
    const auto releaseImage = qScopeGuard([image] { heif_image_release(image); });
    size_t stride = 0;
    const auto *plane = heif_image_get_plane_readonly2(image, heif_channel_interleaved, &stride);
    QImage pixels(plane, heif_image_get_primary_width(image), heif_image_get_primary_height(image), stride, QImage::Format_RGB888);
    if (pixels.isNull()) {
        return {};
    }
    pixels.setColorSpace(sourceColorSpace(primary));
    pixels.convertToColorSpace(QColorSpace::SRgb);
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(95);
    if (!writer.write(pixels)) {
        return {};
    }

    const auto exif = photoExif(context.get(), primary);
    if (!exif.isEmpty() && exif.size() <= 65533) {
        // JPEG APP1 length includes its own two bytes, excluding the marker.
        QByteArray segment("\xff\xe1\0\0", 4);
        qToBigEndian<quint16>(exif.size() + 2, segment.data() + 2);
        jpeg.insert(2, segment + exif);
    }

    return jpeg;
}

bool convertOne(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    const qint64 size = file.size();
    if (size <= 0 || size > 512 * 1024 * 1024) {
        return false;
    }
    const auto source = file.read(size);
    if (source.size() != size) {
        return false;
    }
    const auto jpeg = encode(source);
    if (jpeg.isEmpty()) {
        return false;
    }

    const QFileInfo info(path);
    const QDir dir = info.absoluteDir();
    QTemporaryFile output(dir.filePath(QStringLiteral(".dolphin-XXXXXX.tmp")));
    // Materialize a name even on file systems supporting anonymous temporary
    // files, so a collision can be retried with the same completed file.
    if (!output.open() || output.fileName().isEmpty() || output.write(jpeg) != jpeg.size() || !output.flush()) {
        return false;
    }
    output.close();
    // Same-directory rename publishes only complete images and never replaces
    // an existing file, even if two batches race for the same output name.
    for (int n = 1; ; ++n) {
        const QString suffix = n == 1 ? QStringLiteral(".jpg") : QStringLiteral(" (%1).jpg").arg(n);
        const QString target = dir.filePath(info.completeBaseName() + suffix);
        if (QFileInfo::exists(target)) {
            continue;
        }
        if (output.rename(target)) {
            output.setAutoRemove(false);
            return true;
        }
        if (!QFileInfo::exists(target)) {
            return false;
        }
    }
}
}

bool WindowsHeif::supports(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("hif") || suffix == QLatin1String("heic") || suffix == QLatin1String("heif");
}

QStringList WindowsHeif::convert(const QStringList &paths)
{
    QStringList failed;
    if (heif_init(nullptr).code != heif_error_Ok) {
        for (const auto &path : paths) {
            failed.append(QFileInfo(path).fileName());
        }
        return failed;
    }
    const auto deinit = qScopeGuard([] { heif_deinit(); });
    for (const auto &path : paths) {
        if (!supports(path) || !convertOne(path)) {
            failed.append(QFileInfo(path).fileName());
        }
    }
    return failed;
}
