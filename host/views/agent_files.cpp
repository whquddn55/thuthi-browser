#include "agent_files.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVersionNumber>
#include <algorithm>

#include "app.h"
#include "chrome_assets.h"

namespace {

// Tells our files from others of the same name.
constexpr char kOurs[] = "installed-by: thuthi-browser";

QString AgentDir() { return ProfileDir() + "/agent"; }

QByteArray ReadFile(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool WriteFile(const QString& path, const QByteArray& content) {
  if (QFile::exists(path) && ReadFile(path) == content) return true;
  if (!QDir().mkpath(QFileInfo(path).path())) return false;
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) &&
         file.write(content) == content.size() && file.commit();
}

bool Ours(const QString& path) { return ReadFile(path).contains(kOurs); }

// A folder that terminals usually look in and that needs no administrator.
QString CommandPath() {
#ifdef Q_OS_WIN
  return QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) +
         "/Microsoft/WindowsApps/parallel-browser.cmd";
#else
  return QDir::homePath() + "/.local/bin/parallel-browser";
#endif
}

QString ClaudeDir() {
  const QString set = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
  return set.isEmpty() ? QDir::homePath() + "/.claude" : set;
}

QString GuideDir() { return ClaudeDir() + "/skills/parallel-browser"; }

// The Node of the terminal comes first: version managers move theirs about.
QByteArray CommandScript() {
  const QString node = QFileInfo(FindNode()).canonicalFilePath();
  const QString script = AgentDir() + "/parallel-browser.mjs";
#ifdef Q_OS_WIN
  return QStringLiteral(
             "@echo off\r\nrem %1\r\nsetlocal\r\nset \"NODE=%2\"\r\n"
             "where node >nul 2>nul && set \"NODE=node\"\r\n"
             "\"%NODE%\" \"%3\" %*\r\n")
      .arg(kOurs, QDir::toNativeSeparators(node),
           QDir::toNativeSeparators(script))
      .toUtf8();
#else
  const auto quoted = [](QString path) {
    return "'" + path.replace("'", "'\\''") + "'";
  };
  return QStringLiteral(
             "#!/bin/sh\n# %1\nnode=$(command -v node) || node=%2\n"
             "exec \"$node\" %3 \"$@\"\n")
      .arg(kOurs, quoted(node), quoted(script))
      .toUtf8();
#endif
}

bool WriteCommand() {
  return WriteFile(CommandPath(), CommandScript()) &&
         QFile::setPermissions(
             CommandPath(), QFile::ReadOwner | QFile::WriteOwner |
                                QFile::ExeOwner | QFile::ReadGroup |
                                QFile::ExeGroup | QFile::ReadOther |
                                QFile::ExeOther);
}

bool WriteGuide() {
  const QString prefix = "skill/";
  for (const auto& asset : thuthi_assets::kAgentFiles) {
    const QString path = asset.path;
    if (path.startsWith(prefix) &&
        !WriteFile(GuideDir() + "/" + path.mid(prefix.size()),
                   QByteArray(asset.data, asset.size))) {
      return false;
    }
  }
  return true;
}

bool GuideIsOurs() { return Ours(GuideDir() + "/SKILL.md"); }

#ifndef Q_OS_WIN
// The newest version below |dir|, where |rest| is the program.
QString NewestNode(const QString& dir, const QString& rest) {
  const QDir versions(dir);
  QStringList names = versions.entryList({"v*"}, QDir::Dirs);
  std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
    return QVersionNumber::fromString(a.mid(1)) >
           QVersionNumber::fromString(b.mid(1));
  });
  for (const QString& name : names) {
    const QString path = versions.filePath(name + rest);
    if (QFileInfo(path).isExecutable()) return path;
  }
  return QString();
}
#endif

}  // namespace

QString UnpackAgentFiles() {
  for (const auto& asset : thuthi_assets::kAgentFiles) {
    if (!WriteFile(AgentDir() + "/" + asset.path,
                   QByteArray(asset.data, asset.size))) {
      qWarning("cannot write %s", asset.path);
      return QString();
    }
  }
  // Where it was before there was a folder.
  QFile::remove(ProfileDir() + "/pb-bridge.mjs");
  return AgentDir();
}

QString FindNode() {
  const QString forced = qEnvironmentVariable("THUTHI_NODE");
  if (!forced.isEmpty()) return forced;
  const QString found = QStandardPaths::findExecutable("node");
  if (!found.isEmpty()) return found;
#ifdef Q_OS_WIN
  return QStandardPaths::findExecutable(
      "node", {qEnvironmentVariable("ProgramFiles") + "/nodejs"});
#else
  // A browser started from the desktop does not get the PATH of the shell,
  // which is where version managers put theirs.
  const QString home = QDir::homePath();
  for (const QString& dir :
       {qEnvironmentVariable("FNM_DIR"), home + "/.local/share/fnm",
        home + "/.fnm", home + "/Library/Application Support/fnm"}) {
    if (dir.isEmpty()) continue;
    const QString path =
        NewestNode(dir + "/node-versions", "/installation/bin/node");
    if (!path.isEmpty()) return path;
  }
  const QString nvm = NewestNode(home + "/.nvm/versions/node", "/bin/node");
  if (!nvm.isEmpty()) return nvm;
  return QStandardPaths::findExecutable(
      "node", {home + "/.volta/bin", "/usr/local/bin", "/opt/homebrew/bin",
               "/usr/bin"});
#endif
}

QJsonObject AgentCommandState() {
  const QString path = CommandPath();
  const QString found = QStandardPaths::findExecutable("parallel-browser");
  const QStringList folders =
      qEnvironmentVariable("PATH").split(QDir::listSeparator());
  const QString folder = QFileInfo(path).path();
  QJsonObject state;
  state["path"] = QDir::toNativeSeparators(path);
  state["installed"] = Ours(path);
  state["guide"] = GuideIsOurs();
  state["onPath"] = std::any_of(
      folders.begin(), folders.end(), [&folder](const QString& entry) {
        return QDir::cleanPath(QDir::fromNativeSeparators(entry)) == folder;
      });
  if (!found.isEmpty() && QFileInfo(found) != QFileInfo(path)) {
    state["other"] = QDir::toNativeSeparators(found);
  }
  return state;
}

QString InstallAgentCommand() {
  const QString path = CommandPath();
  if (QFileInfo::exists(path) && !Ours(path)) {
    return QStringLiteral("같은 이름의 다른 명령이 이미 있어 설치하지 않았습니다: %1")
        .arg(QDir::toNativeSeparators(path));
  }
  if (FindNode().isEmpty()) {
    return QStringLiteral("Node.js를 찾지 못했습니다. 먼저 설치하세요.");
  }
  if (UnpackAgentFiles().isEmpty() || !WriteCommand()) {
    return QStringLiteral("%1 파일을 만들지 못했습니다")
        .arg(QDir::toNativeSeparators(path));
  }
  if (QFileInfo::exists(ClaudeDir()) &&
      (!QFileInfo::exists(GuideDir()) || GuideIsOurs()) && !WriteGuide()) {
    return QStringLiteral("명령은 설치했지만 Claude Code용 사용법을 넣지 못했습니다");
  }
  return QString();
}

QString RemoveAgentCommand() {
  bool ok = true;
  if (Ours(CommandPath())) ok = QFile::remove(CommandPath());
  if (GuideIsOurs()) ok = QDir(GuideDir()).removeRecursively() && ok;
  return ok ? QString() : QStringLiteral("모두 지우지 못했습니다");
}

void RefreshAgentCommand() {
  // Another profile may have installed it.
  if (!ReadFile(CommandPath()).contains(
          QDir::toNativeSeparators(AgentDir()).toUtf8()) ||
      !Ours(CommandPath())) {
    return;
  }
  WriteCommand();
  if (GuideIsOurs()) WriteGuide();
}
