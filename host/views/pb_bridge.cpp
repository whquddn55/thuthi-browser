#include "pb_bridge.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVersionNumber>
#include <algorithm>

#include "app.h"
#include "chrome_assets.h"

namespace {

// A browser started from the desktop does not get the shell's PATH, which is
// where nvm puts Node.
QString FindNode() {
  const QString forced = qEnvironmentVariable("THUTHI_NODE");
  if (!forced.isEmpty()) return forced;
  const QString found = QStandardPaths::findExecutable("node");
  if (!found.isEmpty()) return found;
#ifdef Q_OS_WIN
  return QStandardPaths::findExecutable(
      "node", {qEnvironmentVariable("ProgramFiles") + "/nodejs"});
#else
  const QString common = QStandardPaths::findExecutable(
      "node", {"/usr/local/bin", "/opt/homebrew/bin", "/usr/bin"});
  if (!common.isEmpty()) return common;
  QDir versions(QDir::homePath() + "/.nvm/versions/node");
  QStringList names = versions.entryList({"v*"}, QDir::Dirs);
  std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
    return QVersionNumber::fromString(a.mid(1)) >
           QVersionNumber::fromString(b.mid(1));
  });
  for (const QString& name : names) {
    const QString path = versions.filePath(name + "/bin/node");
    if (QFileInfo(path).isExecutable()) return path;
  }
  return QString();
#endif
}

}  // namespace

PbBridge* PbBridge::instance() {
  static PbBridge* bridge = new PbBridge();
  return bridge;
}

PbBridge::PbBridge() {
  restart_timer_.setSingleShot(true);
  connect(&restart_timer_, &QTimer::timeout, this, &PbBridge::launch);
  connect(&process_, &QProcess::readyReadStandardOutput, this,
          &PbBridge::readOutput);
  connect(&process_, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) setState("failed");
          });
  connect(&process_, &QProcess::finished, this,
          [this](int code, QProcess::ExitStatus) {
            if (stopping_ || !enabled_) return;
            qWarning("pb-bridge ended (%d), restarting", code);
            ++failures_;
            setState(failures_ < 5 ? "starting" : "failed");
            restart_timer_.start(std::min(1000 << std::min(failures_, 6), 60000));
          });
}

void PbBridge::setSockets(const QString& cdp, const QString& control) {
  cdp_socket_ = cdp;
  control_socket_ = control;
}

void PbBridge::setEnabled(bool enabled) {
  if (enabled == enabled_) return;
  enabled_ = enabled;
  failures_ = 0;
  if (enabled) {
    stopping_ = false;
    setState("starting");
    // After the sockets are up and the first window is on its way.
    restart_timer_.start(0);
    return;
  }
  shutdown();
  setState("off");
}

void PbBridge::launch() {
  if (!enabled_ || process_.state() != QProcess::NotRunning) return;
  const QString node = FindNode();
  if (node.isEmpty()) {
    setState("no-node");
    return;
  }
  QDir().mkpath(ProfileDir());
  const QString script = ProfileDir() + "/pb-bridge.mjs";
  QSaveFile file(script);
  if (!file.open(QIODevice::WriteOnly) ||
      file.write(thuthi_assets::kPbBridge, thuthi_assets::kPbBridgeSize) < 0 ||
      !file.commit()) {
    qWarning("cannot write %s", qPrintable(script));
    setState("failed");
    return;
  }
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert("CB_CDP_SOCKET", cdp_socket_);
  env.insert("CB_CONTROL_SOCKET", control_socket_);
  process_.setProcessEnvironment(env);
  process_.setProcessChannelMode(QProcess::MergedChannels);
  output_.clear();
  // Its stdin stays open: the bridge ends when that pipe closes, even if we
  // crash.
  process_.start(node, {script});
}

void PbBridge::readOutput() {
  output_ += process_.readAllStandardOutput();
  int end;
  while ((end = output_.indexOf('\n')) >= 0) {
    const QByteArray line = output_.left(end).trimmed();
    output_.remove(0, end + 1);
    const QByteArray mark = "[pb-bridge] status ";
    if (!line.startsWith(mark)) {
      if (!line.isEmpty()) qInfo("%s", line.constData());
      continue;
    }
    const QJsonObject status =
        QJsonDocument::fromJson(line.mid(mark.size())).object();
    failures_ = 0;
    setState(status.value("state").toString("starting"),
             status.value("holder").toVariant().toString());
  }
}

void PbBridge::setState(const QString& state, const QString& holder) {
  if (state == state_ && holder == holder_) return;
  state_ = state;
  holder_ = holder;
  emit changed();
}

void PbBridge::shutdown() {
  stopping_ = true;
  restart_timer_.stop();
  if (process_.state() == QProcess::NotRunning) return;
  process_.closeWriteChannel();
  if (process_.waitForFinished(1500)) return;
  process_.kill();
  process_.waitForFinished(500);
}
