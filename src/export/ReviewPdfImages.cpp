#include "export/ReviewPdfImages.h"

#include <QPainter>

#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>

#ifdef ATK_QT_JPEG
#include <QtJpeg/jpeglib.h>
#else
#include <jpeglib.h>
#endif

namespace atk::exporter::pdfimages {
namespace {

// Keep the state and its cleanup outside the setjmp frame. libjpeg's default
// error handler would otherwise exit the player on a compression failure.
struct JpegEncoder {
    jpeg_compress_struct codec{};
    jpeg_error_mgr errors{};
    std::jmp_buf failure;
    unsigned char* data = nullptr;
    unsigned long length = 0;

    ~JpegEncoder()
    {
        jpeg_destroy_compress(&codec);
        std::free(data);
    }

    bool compress(const QImage& rgb)
    {
        codec.err = jpeg_std_error(&errors);
        codec.client_data = this;
        errors.error_exit = [](j_common_ptr c) {
            std::longjmp(static_cast<JpegEncoder*>(c->client_data)->failure, 1);
        };
        QT_WARNING_PUSH
        QT_WARNING_DISABLE_MSVC(4611) // No automatic objects need unwinding here.
        if (setjmp(failure)) return false;
        QT_WARNING_POP
        jpeg_create_compress(&codec);
        jpeg_mem_dest(&codec, &data, &length);
        codec.image_width = JDIMENSION(rgb.width());
        codec.image_height = JDIMENSION(rgb.height());
        codec.input_components = 3;
        codec.in_color_space = JCS_RGB;
        jpeg_set_defaults(&codec);
        jpeg_set_quality(&codec, 88, TRUE);
        // Preserve thin coloured lines and the edges of drawn text (4:4:4).
        for (int i = 0; i < codec.num_components; ++i) {
            codec.comp_info[i].h_samp_factor = 1;
            codec.comp_info[i].v_samp_factor = 1;
        }
        codec.optimize_coding = TRUE;
        jpeg_start_compress(&codec, TRUE);
        while (codec.next_scanline < codec.image_height) {
            auto* row = const_cast<JSAMPROW>(rgb.constScanLine(int(codec.next_scanline)));
            if (jpeg_write_scanlines(&codec, &row, 1) != 1) return false;
        }
        jpeg_finish_compress(&codec);
        return length != 0;
    }
};

QByteArray losslessRgb(const QImage& rgb)
{
    // PNG Up prediction. Store differences from the previous row, omitting
    // QImage's alignment padding. Subtraction wraps modulo 256 in each channel.
    const qsizetype stride = 3 * qsizetype(rgb.width());
    const qsizetype length = (stride + 1) * rgb.height();
    if (length > std::numeric_limits<int>::max()) return {};
    QByteArray rows(length, Qt::Uninitialized);
    auto* dst = reinterpret_cast<uchar*>(rows.data());
    const uchar* prev = nullptr;
    for (int y = 0; y < rgb.height(); ++y) {
        const auto* src = rgb.constScanLine(y);
        *dst++ = prev ? 2 : 0;
        if (prev) {
            for (qsizetype x = 0; x < stride; ++x) dst[x] = uchar(src[x] - prev[x]);
        } else {
            std::memcpy(dst, src, size_t(stride));
        }
        dst += stride;
        prev = src;
    }
    // PDF needs the zlib stream without qCompress's uncompressed length.
    auto compressed = qCompress(rows, 9);
    compressed.remove(0, 4);
    return compressed;
}

} // namespace

Picture encode(const QImage& image, bool lossless)
{
    const auto rgb = image.convertToFormat(QImage::Format_RGB888);
    if (rgb.isNull()) return {};
    if (lossless || rgb.width() > JPEG_MAX_DIMENSION || rgb.height() > JPEG_MAX_DIMENSION)
        return {rgb.size(), losslessRgb(rgb), true};
    JpegEncoder encoder;
    if (!encoder.compress(rgb)) return {};
    return {rgb.size(), QByteArray(reinterpret_cast<const char*>(encoder.data), encoder.length), false};
}

bool Output::open()
{
    return m_layout.open(QIODevice::WriteOnly) && m_file.open();
}

bool Output::write(QByteArrayView bytes)
{
    return m_file.write(bytes.data(), bytes.size()) == bytes.size();
}

bool Output::draw(QPainter& painter, const QRectF& target, const Picture& picture)
{
    // Qt scales a PDF image's unit square to the target. Give each placement a
    // fresh image key and replace only the two objects emitted by this call.
    // Refuse unexpected output rather than saving a page with a placeholder.
    const auto start = m_layout.pos();
    if (start < m_copied || start != m_layout.size()) return false;
    QImage marker(1, 1, QImage::Format_RGB32);
    marker.fill(Qt::black);
    painter.drawImage(target, marker);
    const auto& layout = m_layout.data();
    const auto stub = layout.mid(start);
    const auto width = stub.indexOf("/Width 1\n/Height 1\n");
    const auto length = stub.indexOf("/Length ");
    if (width <= 0 || length <= width || !stub.left(width).endsWith("/Subtype /Image\n")) return false;
    const auto lengthEnd = stub.indexOf('\n', length);
    const auto sizeObject = stub.lastIndexOf("\nendstream\nendobj\n");
    if (lengthEnd <= length || sizeObject <= lengthEnd || !stub.endsWith("\nendobj\n"))
        return false;
    const auto ref = stub.mid(length, lengthEnd - length);
    if (!ref.endsWith(" 0 R")) return false;
    const auto lengthStart = sizeObject + qsizetype(sizeof("\nendstream\nendobj\n") - 1);
    const auto lengthHeader = ref.split(' ').value(1) + " 0 obj\n";
    if (!stub.mid(lengthStart).startsWith(lengthHeader)) return false;

    const auto columns = QByteArray::number(picture.size.width());
    QByteArray header = "/Width " + columns + "\n/Height " + QByteArray::number(picture.size.height())
                      + "\n/BitsPerComponent 8\n/ColorSpace /DeviceRGB\n" + ref + '\n';
    if (picture.lossless) {
        header += "/Filter /FlateDecode\n/DecodeParms << /Predictor 15 /Colors 3 /BitsPerComponent 8 /Columns "
                + columns + " >>\n";
    } else {
        header += "/Filter /DCTDecode\n";
    }
    header += ">>\nstream\n";
    if (!write(QByteArrayView(layout).sliced(m_copied, start + width - m_copied))
        || !write(header) || !write(picture.bytes) || !write("\nendstream\nendobj\n")) return false;
    m_shifts.insert(start + lengthStart, m_file.pos() - (start + lengthStart));
    if (!write(lengthHeader + QByteArray::number(picture.bytes.size()) + "\nendobj\n")) return false;
    m_copied = m_layout.pos();
    m_shifts.insert(m_copied, m_file.pos() - m_copied);
    return true;
}

bool Output::finish()
{
    // Only the generated layout contains offsets. Rebase Qt's classic xref
    // and trailer, then the normal read-back check validates every object.
    auto& layout = m_layout.buffer();
    const auto trailer = layout.lastIndexOf("startxref\n");
    if (trailer < m_copied) return false;
    const auto value = trailer + qsizetype(sizeof("startxref\n") - 1);
    const auto end = layout.indexOf('\n', value);
    if (end <= value) return false;
    bool ok = false;
    const auto xref = layout.mid(value, end - value).toLongLong(&ok);
    if (!ok || xref < m_copied || xref >= trailer || layout.mid(xref, 7) != "xref\n0 ") return false;
    const auto first = layout.indexOf('\n', xref + 7) + 1;
    if (first <= xref) return false;
    const auto count = layout.mid(xref + 7, first - xref - 8).toLongLong(&ok);
    if (!ok || count < 1 || count > (trailer - first) / 20 || layout.mid(first + count * 20, 7) != "trailer")
        return false;
    for (qint64 i = 1; i < count; ++i) {
        const auto at = first + i * 20;
        const auto old = layout.mid(at, 10).toLongLong(&ok);
        if (!ok || old < 0 || old >= xref) return false;
        const auto offset = old + std::prev(m_shifts.upperBound(old)).value();
        const auto digits = QByteArray::number(offset).rightJustified(10, '0');
        if (digits.size() != 10) return false;
        std::memcpy(layout.data() + at, digits.constData(), 10);
    }
    layout.replace(value, end - value, QByteArray::number(xref + m_shifts.last()));
    if (!write(QByteArrayView(layout).sliced(m_copied)) || !m_file.flush() || m_file.error() != QFile::NoError)
        return false;
    m_file.close();
    return true;
}

} // namespace atk::exporter::pdfimages
