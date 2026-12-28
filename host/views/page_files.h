#pragma once

#include <QByteArray>
#include <QString>
#include <functional>

class BrowserTab;

// Files made from the page in a tab. They show up among the downloads.
enum class PageFile {
  kPdf,          // .pdf
  kPage,         // .mhtml: the page with its pictures in one file
  kPicture,      // .png of what can be seen
  kLongPicture,  // .png from the top to the bottom
};

const char* SuffixOf(PageFile kind);
// A name in the folder for downloads that is still free, after the page's title.
QString FreePathFor(const BrowserTab* tab, PageFile kind);
// |picture| gets the PNG once it is there.
void SavePageFile(BrowserTab* tab, PageFile kind, const QString& path,
                  std::function<void(const QByteArray& png)> picture = nullptr);
