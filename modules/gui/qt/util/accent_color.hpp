/*****************************************************************************
 * Copyright (C) 2027 the NitPlayer authors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * ( at your option ) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston MA 02110-1301, USA.
 *****************************************************************************/
#ifndef ACCENT_COLOR_HPP
#define ACCENT_COLOR_HPP

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
#include <vlc_variables.h>

#include <QColor>
#include <QGuiApplication>
#include <QPalette>
#include <QString>

/**
 * Colors of the "qt-accent-color" option
 *
 * Its value is one of the names below, "system", or any color that QColor knows.
 * The named colors have a shade for dark backgrounds and another one for light
 * backgrounds, so that they are readable on both.
 */
namespace AccentColor
{

struct Named
{
    const char *name;
    const char *onDark;
    const char *onLight;
};

inline constexpr Named named[] = {
    { "default", "#8B6CF0", "#5B35C5" }, // purple, as in the logo
    { "blue",    "#3B8EEA", "#0F6CBD" },
    { "teal",    "#17A398", "#00756F" },
    { "green",   "#3FA45B", "#107C10" },
    { "yellow",  "#F2B600", "#946B00" },
    { "orange",  "#FF8800", "#FF610A" },
    { "red",     "#EE5259", "#C42B1C" },
    { "pink",    "#E65AA8", "#BF2C83" },
};

inline QColor resolve(const QString &value, bool dark)
{
    for (const Named &color : named)
        if (value == QLatin1String(color.name))
            return QColor(dark ? color.onDark : color.onLight);

    QColor color;
    if (value == QLatin1String("system"))
        color = qGuiApp->palette().color(QPalette::Normal, QPalette::Accent);
    else
        color = QColor(value);

    return color.isValid() ? color : resolve(QStringLiteral("default"), dark);
}

template <typename T>
inline QColor resolve(T *obj, bool dark)
{
    char *value = var_InheritString(obj, "qt-accent-color");
    const QColor color = resolve(QString::fromUtf8(value), dark);
    free(value);
    return color;
}

/** Shade for a pressed button */
inline QColor pressed(const QColor &accent)
{
    return accent.darker(115);
}

/** Color of a text on top of the accent color */
inline QColor text(const QColor &accent)
{
    // Only the very bright colors, such as yellow, need a dark text
    const double luminance = 0.2126 * accent.redF() * accent.redF()
                           + 0.7152 * accent.greenF() * accent.greenF()
                           + 0.0722 * accent.blueF() * accent.blueF();
    return luminance > 0.5 ? Qt::black : Qt::white;
}

} // namespace AccentColor

#endif // ACCENT_COLOR_HPP
