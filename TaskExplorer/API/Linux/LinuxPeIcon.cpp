#include "stdafx.h"
#include "LinuxPeIcon.h"

#include <QtCore/QFile>
#include <QtCore/QList>
#include <QtCore/QtEndian>

namespace {

constexpr quint32 kRtIcon = 3;
constexpr quint32 kRtGroupIcon = 14;
constexpr int kMaxImages = 32;            // a group listing more than this is not an icon
constexpr quint32 kMaxImageBytes = 4u << 20; // nor is a 4 MB "image"

// The mapped file, with every read bounds-checked.
struct View
{
    const uchar *data = nullptr;
    quint64 size = 0;

    bool has(quint64 offset, quint64 length) const { return offset <= size && length <= size - offset; }
    quint8 u8(quint64 o) const { return data[o]; }
    quint16 u16(quint64 o) const { return qFromLittleEndian<quint16>(data + o); }
    quint32 u32(quint64 o) const { return qFromLittleEndian<quint32>(data + o); }
};

struct Section
{
    quint32 virtualAddress;
    quint32 virtualSize;
    quint32 rawOffset;
    quint32 rawSize;
};

// A relative virtual address as a file offset, or -1 when no section holds it.
qint64 rvaToOffset(const QList<Section> &sections, quint32 rva)
{
    for (const Section &s : sections) {
        const quint32 span = qMax(s.virtualSize, s.rawSize);
        if (rva >= s.virtualAddress && rva - s.virtualAddress < span) {
            const quint32 delta = rva - s.virtualAddress;
            if (delta >= s.rawSize)
                return -1; // in the section's zero-filled tail: not in the file
            return qint64(s.rawOffset) + delta;
        }
    }
    return -1;
}

struct Resources
{
    View view;
    QList<Section> sections;
    quint64 root = 0; // file offset of the resource directory

    // The entries of the directory at \a dirOffset (relative to the root):
    // pairs of (id or name offset, offset to data or subdirectory).
    QList<QPair<quint32, quint32>> entries(quint32 dirOffset) const
    {
        QList<QPair<quint32, quint32>> out;
        const quint64 dir = root + dirOffset;
        if (!view.has(dir, 16))
            return out;
        const int count = int(view.u16(dir + 12)) + int(view.u16(dir + 14));
        if (!view.has(dir + 16, quint64(count) * 8))
            return out;
        for (int i = 0; i < count; ++i) {
            const quint64 e = dir + 16 + quint64(i) * 8;
            out.append({view.u32(e), view.u32(e + 4)});
        }
        return out;
    }

    // Follows a subdirectory down to its first leaf (the first language), and
    // returns that resource's bytes as (file offset, size); size 0 on failure.
    QPair<quint64, quint32> firstLeaf(quint32 offset, int depth = 0) const
    {
        if (depth > 3)
            return {0, 0};
        if (offset & 0x80000000u) {
            const auto sub = entries(offset & 0x7fffffffu);
            if (sub.isEmpty())
                return {0, 0};
            return firstLeaf(sub.first().second, depth + 1);
        }
        const quint64 entry = root + offset;
        if (!view.has(entry, 16))
            return {0, 0};
        const quint32 size = view.u32(entry + 4);
        const qint64 at = rvaToOffset(sections, view.u32(entry));
        if (at < 0 || size == 0 || !view.has(quint64(at), size))
            return {0, 0};
        return {quint64(at), size};
    }
};

} // namespace

QByteArray LinuxPeIcon(const QString &path, int preferredSize)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const qint64 fileSize = file.size();
    if (fileSize < 0x100)
        return {};
    const uchar *mapped = file.map(0, fileSize);
    if (!mapped)
        return {};

    Resources res;
    res.view = {mapped, quint64(fileSize)};
    const View &v = res.view;

    // DOS header -> "PE\0\0" -> COFF header -> optional header.
    if (v.u16(0) != 0x5a4d)
        return {};
    const quint64 pe = v.u32(0x3c);
    if (!v.has(pe, 24) || v.u32(pe) != 0x00004550)
        return {};
    const int sectionCount = v.u16(pe + 6);
    const quint64 optional = pe + 24;
    const quint32 optionalSize = v.u16(pe + 20);
    if (!v.has(optional, optionalSize) || optionalSize < 2)
        return {};
    const quint16 magic = v.u16(optional);
    const quint64 directories = optional + (magic == 0x20b ? 112 : magic == 0x10b ? 96 : 0);
    if (directories == optional)
        return {};
    // Data directory 2 is the resource table: RVA, size.
    if (directories + 3 * 8 > optional + optionalSize)
        return {};
    const quint32 resourceRva = v.u32(directories + 2 * 8);
    if (resourceRva == 0)
        return {};

    const quint64 sectionTable = optional + optionalSize;
    if (sectionCount > 96 || !v.has(sectionTable, quint64(sectionCount) * 40))
        return {};
    for (int i = 0; i < sectionCount; ++i) {
        const quint64 s = sectionTable + quint64(i) * 40;
        res.sections.append({v.u32(s + 12), v.u32(s + 8), v.u32(s + 20), v.u32(s + 16)});
    }
    const qint64 root = rvaToOffset(res.sections, resourceRva);
    if (root < 0)
        return {};
    res.root = quint64(root);

    // Level one: the resource types. Ids only -- a named type is neither.
    quint32 groupDir = 0, iconDir = 0;
    for (const auto &[id, offset] : res.entries(0)) {
        if (id & 0x80000000u)
            continue;
        if (id == kRtGroupIcon)
            groupDir = offset;
        else if (id == kRtIcon)
            iconDir = offset;
    }
    if (!(groupDir & 0x80000000u) || !(iconDir & 0x80000000u))
        return {};

    // The first group in the directory is the one Explorer shows for the file.
    const auto groups = res.entries(groupDir & 0x7fffffffu);
    if (groups.isEmpty())
        return {};
    const auto [groupAt, groupSize] = res.firstLeaf(groups.first().second);
    if (groupSize < 6 || v.u16(groupAt + 2) != 1)
        return {};
    const int imageCount = v.u16(groupAt + 4);
    if (imageCount == 0 || imageCount > kMaxImages || groupSize < 6u + quint32(imageCount) * 14u)
        return {};

    // Which image: one, because this is bytes on their way to an image reader
    // that will decode the first image it finds and scale that. The size asked
    // for when the program has it; otherwise the next one up, since scaling
    // down is cheap and scaling up is ugly; otherwise the largest there is.
    // Among images of one size the deepest.
    struct Image { int edge; int bits; quint64 entry; quint16 id; };
    QList<Image> all, keep;
    for (int i = 0; i < imageCount; ++i) {
        const quint64 e = groupAt + 6 + quint64(i) * 14;
        const int edge = v.u8(e) ? v.u8(e) : 256; // 0 means 256
        all.append({edge, int(v.u16(e + 6)), e, v.u16(e + 12)});
    }
    const auto better = [preferredSize](const Image &a, const Image &b) {
        const bool aFits = a.edge >= preferredSize, bFits = b.edge >= preferredSize;
        if (aFits != bFits)
            return aFits;
        if (a.edge != b.edge)
            return aFits ? a.edge < b.edge : a.edge > b.edge;
        return a.bits > b.bits;
    };
    Image best = all.first();
    for (const Image &image : std::as_const(all)) {
        if (better(image, best))
            best = image;
    }
    keep.append(best);

    // The RT_ICON resources those entries name.
    const auto icons = res.entries(iconDir & 0x7fffffffu);
    struct Blob { Image image; quint64 at; quint32 size; };
    QList<Blob> blobs;
    for (const Image &image : std::as_const(keep)) {
        for (const auto &[id, offset] : icons) {
            if (id != image.id)
                continue;
            const auto [at, size] = res.firstLeaf(offset);
            if (size > 0 && size <= kMaxImageBytes)
                blobs.append({image, at, size});
            break;
        }
    }
    if (blobs.isEmpty())
        return {};

    // An .ico: ICONDIR, one ICONDIRENTRY per image, then the images. An entry
    // is the group's entry with the resource id replaced by a file offset.
    QByteArray ico;
    const auto put16 = [&ico](quint16 value) {
        char b[2];
        qToLittleEndian(value, b);
        ico.append(b, 2);
    };
    const auto put32 = [&ico](quint32 value) {
        char b[4];
        qToLittleEndian(value, b);
        ico.append(b, 4);
    };
    put16(0);
    put16(1);
    put16(quint16(blobs.size()));
    quint32 offset = 6 + quint32(blobs.size()) * 16;
    for (const Blob &blob : std::as_const(blobs)) {
        ico.append(reinterpret_cast<const char *>(v.data + blob.image.entry), 8); // w, h, colors, reserved, planes, bits
        put32(blob.size);
        put32(offset);
        offset += blob.size;
    }
    for (const Blob &blob : std::as_const(blobs))
        ico.append(reinterpret_cast<const char *>(v.data + blob.at), qsizetype(blob.size));
    return ico;
}
