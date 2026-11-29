#pragma once
#include <QByteArray>
#include <QString>

//
// The icon a Windows program carries, read from its resources without Windows.
//
// For the processes running under Wine: their image is a PE file, no desktop
// entry names it, and so they were the one kind of program here with nothing to
// show but the placeholder - while carrying their own icon the whole time.
//
// A PE keeps its icons in the .rsrc section: an RT_GROUP_ICON resource lists the
// sizes and depths one icon comes in, and each of those is an RT_ICON resource
// of its own. One of them behind a six-byte header and a directory entry is,
// byte for byte, an .ico file, which is what this returns - bytes for an image
// reader, like every other icon the collector hands out. Reading it needs Qt's
// ICO image plugin at the viewer, which the Linux bundle ships.
//
// The first icon group, as Explorer does, and of it the image nearest to
// PreferredSize. Empty when the file is not a PE, has no icon, or is damaged:
// every offset is checked against the file, so a hostile header yields nothing
// rather than a read out of bounds. The file is mapped, not read, so only the
// pages actually looked at are touched however large the program is.
//
QByteArray LinuxPeIcon(const QString& Path, int PreferredSize = 48);
