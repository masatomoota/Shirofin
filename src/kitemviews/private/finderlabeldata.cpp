/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "finderlabeldata.h"

#include <QStringView>
#include <QXmlStreamReader>

namespace FinderLabelData
{
namespace
{
constexpr qsizetype MaxDataSize = 16384;

quint64 readBigEndian(QByteArrayView data, qsizetype offset, qsizetype width, bool *ok)
{
    if (width < 1 || width > 8 || offset < 0 || offset > data.size() || width > data.size() - offset) {
        *ok = false;
        return 0;
    }
    quint64 value = 0;
    for (qsizetype i = 0; i < width; ++i) {
        value = (value << 8) | static_cast<unsigned char>(data[offset + i]);
    }
    return value;
}

int colorFromTag(QStringView tag)
{
    const qsizetype separator = tag.lastIndexOf(QLatin1Char('\n'));
    if (separator < 0 || separator + 2 != tag.size()) {
        return 0;
    }
    const QChar digit = tag.at(separator + 1);
    return digit >= QLatin1Char('1') && digit <= QLatin1Char('7') ? digit.digitValue() : 0;
}

int fromXml(QByteArrayView data)
{
    const QByteArray xmlData = data.toByteArray();
    QXmlStreamReader xml(xmlData);
    xml.setEntityExpansionLimit(0);
    if (!xml.readNextStartElement() || xml.name() != QLatin1String("plist")) {
        return 0;
    }
    if (!xml.readNextStartElement() || xml.name() != QLatin1String("array")) {
        return 0;
    }

    int color = 0;
    while (xml.readNextStartElement()) {
        if (xml.name() != QLatin1String("string")) {
            return 0;
        }
        const QString tag = xml.readElementText(QXmlStreamReader::ErrorOnUnexpectedElement);
        if (xml.hasError()) {
            return 0;
        }
        if (color == 0) {
            color = colorFromTag(QStringView(tag));
        }
    }
    if (xml.hasError() || !xml.isEndElement() || xml.name() != QLatin1String("array")) {
        return 0;
    }
    if (xml.readNextStartElement()) {
        return 0;
    }
    if (xml.hasError() || !xml.isEndElement() || xml.name() != QLatin1String("plist")) {
        return 0;
    }
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            return 0;
        }
    }
    return xml.hasError() ? 0 : color;
}

class BinaryPlist
{
public:
    explicit BinaryPlist(QByteArrayView data)
        : m_data(data)
    {
    }

    int parse()
    {
        if (m_data.size() < 40 || m_data.first(8) != QByteArrayView("bplist00", 8)) {
            return 0;
        }
        const qsizetype trailer = m_data.size() - 32;
        m_offsetWidth = static_cast<unsigned char>(m_data[trailer + 6]);
        m_referenceWidth = static_cast<unsigned char>(m_data[trailer + 7]);
        bool ok = true;
        const quint64 objectCount = readBigEndian(m_data, trailer + 8, 8, &ok);
        const quint64 topObject = readBigEndian(m_data, trailer + 16, 8, &ok);
        const quint64 tableOffset = readBigEndian(m_data, trailer + 24, 8, &ok);
        if (!ok || m_offsetWidth < 1 || m_offsetWidth > 8 || m_referenceWidth < 1 || m_referenceWidth > 8 || objectCount == 0 || objectCount > 16376
            || topObject >= objectCount || tableOffset < 8 || tableOffset >= static_cast<quint64>(trailer)
            || objectCount > (static_cast<quint64>(trailer) - tableOffset) / m_offsetWidth
            || tableOffset + objectCount * m_offsetWidth != static_cast<quint64>(trailer)) {
            return 0;
        }

        m_tableOffset = tableOffset;
        m_offsets.reserve(static_cast<qsizetype>(objectCount));
        for (quint64 i = 0; i < objectCount; ++i) {
            const quint64 offset = readBigEndian(m_data, static_cast<qsizetype>(tableOffset + i * m_offsetWidth), m_offsetWidth, &ok);
            if (!ok || offset < 8 || offset >= tableOffset) {
                return 0;
            }
            m_offsets.append(offset);
        }

        const Object array = object(topObject);
        if (!array.valid || array.type != 0xA || array.payloadOffset > m_tableOffset
            || array.count > (m_tableOffset - array.payloadOffset) / m_referenceWidth) {
            return 0;
        }
        int color = 0;
        // Repeated references or overlapping objects must not turn a tiny
        // attribute into quadratic decoding work.
        quint64 remaining = 4 * m_tableOffset;
        for (quint64 i = 0; i < array.count; ++i) {
            const quint64 reference = readBigEndian(m_data, static_cast<qsizetype>(array.payloadOffset + i * m_referenceWidth), m_referenceWidth, &ok);
            if (!ok || reference >= objectCount) {
                return 0;
            }
            const Object value = object(reference);
            if (!value.valid || (value.type != 0x5 && value.type != 0x6)) {
                return 0;
            }
            if (value.count > remaining) {
                return 0;
            }
            remaining -= value.count;
            const QString text = value.type == 0x5 ? asciiString(value, &ok) : utf16String(value, &ok);
            if (!ok) {
                return 0;
            }
            if (color == 0) {
                color = colorFromTag(QStringView(text));
            }
        }
        return color;
    }

private:
    struct Object {
        quint8 type = 0;
        quint64 count = 0;
        quint64 payloadOffset = 0;
        bool valid = false;
    };

    Object object(quint64 index) const
    {
        Object result;
        if (index >= static_cast<quint64>(m_offsets.size())) {
            return result;
        }
        const quint64 offset = m_offsets.at(static_cast<qsizetype>(index));
        bool ok = true;
        const quint8 marker = static_cast<unsigned char>(m_data[static_cast<qsizetype>(offset)]);
        result.type = marker >> 4;
        const quint8 info = marker & 0x0f;
        result.count = info;
        result.payloadOffset = offset + 1;
        if (info == 0x0f) {
            if (result.payloadOffset >= m_tableOffset) {
                return {};
            }
            const quint8 integerMarker = static_cast<unsigned char>(m_data[static_cast<qsizetype>(result.payloadOffset)]);
            const quint8 integerWidth = integerMarker & 0x0f;
            if ((integerMarker >> 4) != 0x1 || integerWidth > 3) {
                return {};
            }
            const qsizetype width = qsizetype(1) << integerWidth;
            if (static_cast<quint64>(width) + 1 > m_tableOffset - result.payloadOffset) {
                return {};
            }
            result.count = readBigEndian(m_data, static_cast<qsizetype>(result.payloadOffset + 1), width, &ok);
            result.payloadOffset += 1 + width;
        }
        result.valid = ok && result.payloadOffset <= m_tableOffset;
        return result;
    }

    QString asciiString(const Object &value, bool *ok) const
    {
        if (value.count > m_tableOffset - value.payloadOffset) {
            *ok = false;
            return {};
        }
        QString result;
        result.reserve(static_cast<qsizetype>(value.count));
        for (quint64 i = 0; i < value.count; ++i) {
            const unsigned char byte = static_cast<unsigned char>(m_data[static_cast<qsizetype>(value.payloadOffset + i)]);
            if (byte > 0x7f) {
                *ok = false;
                return {};
            }
            result.append(QChar(byte));
        }
        return result;
    }

    QString utf16String(const Object &value, bool *ok) const
    {
        if (value.count > (m_tableOffset - value.payloadOffset) / 2) {
            *ok = false;
            return {};
        }
        QString result;
        result.reserve(static_cast<qsizetype>(value.count));
        for (quint64 i = 0; i < value.count; ++i) {
            const quint16 codeUnit = static_cast<quint16>(readBigEndian(m_data, static_cast<qsizetype>(value.payloadOffset + i * 2), 2, ok));
            result.append(QChar(codeUnit));
        }
        return result;
    }

    QByteArrayView m_data;
    quint8 m_offsetWidth = 0;
    quint8 m_referenceWidth = 0;
    quint64 m_tableOffset = 0;
    QList<quint64> m_offsets;
};
}

int fromTags(QByteArrayView data)
{
    if (data.isEmpty() || data.size() > MaxDataSize) {
        return 0;
    }
    if (data.startsWith(QByteArrayView("bplist00", 8))) {
        return BinaryPlist(data).parse();
    }
    if (data.startsWith(QByteArrayView("\xEF\xBB\xBF"))) {
        data = data.sliced(3);
    }
    const auto prefix = data.trimmed();
    if (prefix.startsWith(QByteArrayView("<?xml")) || prefix.startsWith(QByteArrayView("<plist"))) {
        return fromXml(data);
    }
    return 0;
}

int fromFinderInfo(QByteArrayView data)
{
    qsizetype offset = 0;
    if (data.size() == 60) {
        if (data.first(4) != QByteArrayView("AFP\0", 4) || data.mid(4, 4) != QByteArrayView("\0\0\1\0", 4)) {
            return 0;
        }
        offset = 16;
    } else if (data.size() != 32) {
        return 0;
    }
    return (static_cast<unsigned char>(data[offset + 9]) >> 1) & 0x07;
}
}
