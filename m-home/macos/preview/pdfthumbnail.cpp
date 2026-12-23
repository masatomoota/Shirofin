// SPDX-License-Identifier: GPL-2.0-or-later
#include "pdfpage.h"

#include <KIO/ThumbnailCreator>
#include <KPluginFactory>

#include <QSize>
#include <QUrl>

class PdfThumbnailCreator : public KIO::ThumbnailCreator
{
    Q_OBJECT
public:
    using KIO::ThumbnailCreator::ThumbnailCreator;

    KIO::ThumbnailResult create(const KIO::ThumbnailRequest &request) override
    {
        const QString path = request.url().toLocalFile();
        const QImage image = DolphinMacPdfPreview::renderFirstPage(path, request.targetSize());
        return image.isNull() ? KIO::ThumbnailResult::fail() : KIO::ThumbnailResult::pass(image);
    }
};

K_PLUGIN_CLASS_WITH_JSON(PdfThumbnailCreator, "pdfthumbnail.json")

#include "pdfthumbnail.moc"
