// SPDX-License-Identifier: GPL-2.0-or-later
#include "pdfpage.h"

#include <QCoreApplication>
#include <QColor>
#include <QFile>
#include <QPoint>
#include <QTemporaryDir>

#include <cstdlib>
#include <cstdio>
#include <vector>

namespace
{
QByteArray streamObject(const QByteArray &content)
{
    return "<< /Length " + QByteArray::number(content.size()) + " >>\nstream\n" + content + "endstream";
}

QByteArray makePdf()
{
    const QByteArray firstPageContent =
        "1 0 0 rg 0 0 100 50 re f\n"
        "0 1 0 rg 0 50 100 50 re f\n"
        "0 0 1 rg 100 0 100 50 re f\n"
        "1 1 0 rg 100 50 100 50 re f\n";
    const QByteArray secondPageContent = "1 0 1 rg 0 0 500 100 re f\n";
    const std::vector<QByteArray> objects = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R 5 0 R] /Count 2 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Rotate 90 /Resources << >> /Contents 4 0 R >>",
        streamObject(firstPageContent),
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 500 100] /Resources << >> /Contents 6 0 R >>",
        streamObject(secondPageContent),
    };

    QByteArray pdf = "%PDF-1.4\n";
    std::vector<qint64> offsets;
    offsets.reserve(objects.size() + 1);
    offsets.push_back(0);
    for (size_t index = 0; index < objects.size(); ++index) {
        offsets.push_back(pdf.size());
        pdf += QByteArray::number(index + 1) + " 0 obj\n" + objects[index] + "\nendobj\n";
    }

    const qint64 xrefOffset = pdf.size();
    pdf += "xref\n0 " + QByteArray::number(offsets.size()) + "\n0000000000 65535 f \n";
    for (size_t index = 1; index < offsets.size(); ++index) {
        pdf += QByteArray::number(offsets[index]).rightJustified(10, '0') + " 00000 n \n";
    }
    pdf += "trailer\n<< /Size " + QByteArray::number(offsets.size()) + " /Root 1 0 R >>\nstartxref\n";
    pdf += QByteArray::number(xrefOffset) + "\n%%EOF\n";
    return pdf;
}

bool writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

bool colorNear(const QColor &actual, const QColor &expected)
{
    constexpr int tolerance = 8;
    return std::abs(actual.red() - expected.red()) <= tolerance
        && std::abs(actual.green() - expected.green()) <= tolerance
        && std::abs(actual.blue() - expected.blue()) <= tolerance;
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir tempDir;
    if (!tempDir.isValid()) {
        std::fputs("Could not create temporary test directory\n", stderr);
        return 1;
    }

    const QString pdfPath = tempDir.filePath(QStringLiteral("rotated-two-page.pdf"));
    if (!writeFile(pdfPath, makePdf())) {
        std::fputs("Could not write synthetic PDF\n", stderr);
        return 1;
    }

    const QImage image = DolphinMacPdfPreview::renderFirstPage(pdfPath, QSize(300, 300));
    if (image.size() != QSize(150, 300)) {
        std::fprintf(stderr, "Unexpected rotated first-page size: %d x %d\n", image.width(), image.height());
        return 1;
    }

    const struct {
        QPoint position;
        QColor expected;
        const char *description;
    } colorChecks[] = {
        {QPoint(1, 1), Qt::red, "top-left scale and rotation"},
        {QPoint(image.width() / 4, image.height() / 4), Qt::red, "top-left quadrant"},
        {QPoint(image.width() * 3 / 4, image.height() / 4), Qt::green, "top-right quadrant"},
        {QPoint(image.width() / 4, image.height() * 3 / 4), Qt::blue, "bottom-left quadrant"},
        {QPoint(image.width() * 3 / 4, image.height() * 3 / 4), Qt::yellow, "bottom-right quadrant"},
    };
    for (const auto &check : colorChecks) {
        if (!colorNear(image.pixelColor(check.position), check.expected)) {
            const QColor actual = image.pixelColor(check.position);
            std::fprintf(stderr, "PDF %s mismatch: expected rgb(%d,%d,%d), got rgb(%d,%d,%d)\n",
                         check.description,
                         check.expected.red(), check.expected.green(), check.expected.blue(),
                         actual.red(), actual.green(), actual.blue());
            return 1;
        }
    }

    const QImage boundedImage = DolphinMacPdfPreview::renderFirstPage(pdfPath, QSize(4096, 4096));
    if (boundedImage.isNull() || boundedImage.width() > 1024 || boundedImage.height() > 1024) {
        std::fputs("Rendered image exceeded the memory bound\n", stderr);
        return 1;
    }

    const QString invalidPath = tempDir.filePath(QStringLiteral("not-a-pdf.pdf"));
    if (!writeFile(invalidPath, "not a PDF") || !DolphinMacPdfPreview::renderFirstPage(invalidPath, QSize(128, 128)).isNull()) {
        std::fputs("Invalid PDF was not rejected\n", stderr);
        return 1;
    }

    if (!DolphinMacPdfPreview::renderFirstPage(pdfPath, QSize(0, 128)).isNull()) {
        std::fputs("Invalid target size was not rejected\n", stderr);
        return 1;
    }

    std::puts("PDF thumbnail smoke passed: first page, rotation, size cap, invalid input");
    return 0;
}
