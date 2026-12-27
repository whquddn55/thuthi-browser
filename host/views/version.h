#pragma once

#include <QString>

// From the file VERSION, which every platform shares.
QString AppVersion();

// Whether |a| is later than |b|: 1.10.0 is later than 1.9.2.
bool IsLaterVersion(const QString& a, const QString& b);
