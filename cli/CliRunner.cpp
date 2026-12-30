/*
 *  Copyright (C) 2026 Dominic Battré
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "CliRunner.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>

#include <juce_audio_formats/juce_audio_formats.h>

#if !JUCE_WINDOWS
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "../audio_plugin/analysis/Aggregate.h"
#include "../audio_plugin/analysis/AnalyzeSession.h"
#include "../audio_plugin/analysis/HtmlReport.h"
#include "../audio_plugin/analysis/MasterReport.h"
#include "../audio_plugin/analysis/Recommend.h"
#include "../audio_plugin/analysis/Suggestions.h"
#include "../audio_plugin/check/RoundRobinCheck.h"
#include "../audio_plugin/hosting/HostedPluginManager.h"
#include "../audio_plugin/hosting/KontaktNkiLoader.h"
#include "../audio_plugin/hosting/NksPresetLoader.h"
#include "../audio_plugin/hosting/OpusPresetLoader.h"
#include "../audio_plugin/hosting/VstPresetLoader.h"
#include "../audio_plugin/io/ExpressionMapIO.h"
#include "../audio_plugin/io/YamlIO.h"
#include "../audio_plugin/measure/AdaptiveRepetitions.h"
#include "../audio_plugin/measure/Cc1ZoneProber.h"
#include "../audio_plugin/measure/Cell.h"
#include "../audio_plugin/measure/DynamicsProber.h"
#include "../audio_plugin/measure/MetricsRead.h"
#include "../audio_plugin/measure/MidiBuilders.h"
#include "../audio_plugin/measure/OfflineRenderer.h"
#include "../audio_plugin/measure/Pipeline.h"
#include "../audio_plugin/measure/PlanExpansion.h"
#include "../audio_plugin/measure/RangeProber.h"
#include "../audio_plugin/measure/VelocityZoneProber.h"
#include "../audio_plugin/project/PatchIO.h"
#include "../audio_plugin/project/PluginLoader.h"
#include "../audio_plugin/project/ProjectIO.h"
#include "../audio_plugin/project/ProjectScaffold.h"
#include "../audio_plugin/schemas/Articulation.h"
#include "../audio_plugin/schemas/Manifest.h"
#include "../audio_plugin/schemas/Plugin.h"

namespace vstdelayest::cli {

namespace {

/** Message-loop pump after loading a plugin + applying its state so plugins
 *  that finish restoring asynchronously on the message thread settle before
 *  the first render. */
constexpr int kPluginStateSettleMs = 1000;

std::string nowUtcIso() {
  return juce::Time::getCurrentTime().toISO8601(true).toStdString();
}

std::vector<std::string> splitCommaList(const std::string &csv) {
  std::vector<std::string> out;
  std::stringstream ss(csv);
  std::string item;
  while (std::getline(ss, item, ',')) {
    if (!item.empty())
      out.push_back(item);
  }
  return out;
}

bool parseIntStrict(const std::string &s, int &outVal) {
  try {
    std::size_t idx = 0;
    const int val = std::stoi(s, &idx);
    if (idx != s.size())
      return false;
    outVal = val;
    return true;
  } catch (...) {
    return false;
  }
}

bool parseDoubleStrict(const std::string &s, double &outVal) {
  try {
    std::size_t idx = 0;
    const double val = std::stod(s, &idx);
    if (idx != s.size() || !std::isfinite(val))
      return false;
    outVal = val;
    return true;
  } catch (...) {
    return false;
  }
}

juce::File resolveRelativePath(const std::string &rawPath,
                               const juce::File &baseDir) {
  if (rawPath.empty())
    return {};
  const juce::String p(rawPath);
  if (juce::File::isAbsolutePath(p))
    return juce::File(p);
  if (baseDir.getFullPathName().isNotEmpty())
    return baseDir.getChildFile(p);
  return juce::File::getCurrentWorkingDirectory().getChildFile(p);
}

juce::File makeUniqueRunDir(const project::Project &proj) {
  const auto stamp =
      juce::Time::getCurrentTime().toISO8601(true).replaceCharacter(':', '-');
  const auto runsDir = proj.root().getChildFile("runs");
  auto candidate = runsDir.getChildFile(stamp);
  int suffix = 1;
  while (candidate.exists()) {
    candidate = runsDir.getChildFile(stamp + "_" + juce::String(suffix));
    ++suffix;
  }
  return candidate;
}

std::string effectiveDetectorName(const schemas::Articulation &art) {
  switch (art.type) {
  case schemas::ArticulationType::Short:
    return art.shortOnset.has_value()
               ? art.shortOnset->kind
               : std::string(schemas::kDefaultShortOnsetDetector);
  case schemas::ArticulationType::Legato:
    return art.legatoOnset.has_value()
               ? art.legatoOnset->kind
               : std::string(schemas::kDefaultLegatoOnsetDetector);
  case schemas::ArticulationType::Sustain:
  case schemas::ArticulationType::Trill:
  case schemas::ArticulationType::FromPrefix:
    return art.sustainOnset.has_value()
               ? art.sustainOnset->kind
               : std::string(schemas::kDefaultSustainOnsetDetector);
  }
  return schemas::kDefaultSustainOnsetDetector;
}

int pickSafeMidNote(int low, int high, const std::set<int> &excluded) {
  const int mid = std::clamp((low + high) / 2, 0, 127);
  if (excluded.count(mid) == 0)
    return mid;
  for (int offset = 1; offset <= 24; ++offset) {
    if (mid + offset <= high && excluded.count(mid + offset) == 0)
      return mid + offset;
    if (mid - offset >= low && excluded.count(mid - offset) == 0)
      return mid - offset;
  }
  return mid;
}

void writeFailureSummary(const juce::File &projectDir,
                         const schemas::BatchInstrument *batchInst,
                         double durationSec, const std::string &errorMsg) {
  if (!projectDir.isDirectory())
    return;

  schemas::InstrumentSummary summary;
  summary.status = schemas::BatchItemStatus::Failed;
  summary.durationSec = durationSec;
  summary.completedUtc = nowUtcIso();
  summary.error = errorMsg;
  if (batchInst != nullptr) {
    summary.id = batchInst->id;
    summary.library = batchInst->library;
    summary.instrument = batchInst->instrument;
    summary.pluginName = batchInst->pluginName;
  }

  try {
    schemas::saveInstrumentSummary(
        projectDir.getChildFile("latest_summary.yaml"), summary);
  } catch (...) {
    // Best-effort failure summary persistence.
  }
}

void importExpressionMapIfNeeded(project::Project &project,
                                 const schemas::BatchInstrument &batchInst,
                                 const schemas::SamplingProfileConfig &profile,
                                 const juce::File &planDir,
                                 std::set<int> &outKeyswitchNotes,
                                 std::ostream &out) {
  if (batchInst.expressionMapPath.empty()) {
    if (project.hasArticulations())
      return;

    // Single-articulation instrument (no expression map / no keyswitches):
    // synthesize one default articulation from the instrument name.
    const auto artsDir = project.root().getChildFile("articulations");
    if (!artsDir.exists())
      artsDir.createDirectory();

    schemas::Articulation art;
    art.name = !batchInst.instrument.empty()
                   ? batchInst.instrument
                   : (!project.name().isEmpty() ? project.name().toStdString()
                                                : std::string("Default"));
    art.type = io::ExpressionMapIO::classifyArticulationName(
        juce::String::fromUTF8(art.name.c_str()));
    art.patch = project.data().patchYaml;

    if (art.type == schemas::ArticulationType::Legato)
      art.legato = schemas::LegatoConfig{};

    const bool cc1Locked = batchInst.cc1OffForShorts &&
                           art.type == schemas::ArticulationType::Short;
    schemas::resetArticulationToProfile(art, profile, batchInst, cc1Locked,
                                        false);

    std::string fileKey = measure::sanitiseArticulationKey(art.name);
    if (fileKey.empty())
      fileKey = "default";
    const auto artFile = artsDir.getChildFile(juce::String(fileKey) + ".yaml");
    io::YamlIO::saveAtomic(artFile, YAML::Node(art));

    project.refresh();
    project::ProjectIO::save(project);
    out << "[run-one] Created default single articulation '" << art.name
        << "' (" << schemas::toString(art.type) << ").\n";
    return;
  }

  const auto exprFile =
      resolveRelativePath(batchInst.expressionMapPath, planDir);
  const auto parsed = io::ExpressionMapIO::load(exprFile);
  if (!parsed.ok()) {
    throw std::runtime_error("Failed to load expression map '" +
                             exprFile.getFullPathName().toStdString() +
                             "': " + parsed.errorMessage.toStdString());
  }

  outKeyswitchNotes = parsed.keyswitchNotes;

  if (project.hasArticulations()) {
    out << "[run-one] Project already has "
        << project.articulationFiles().size()
        << " articulation(s); skipping expression map import.\n";
    return;
  }

  const auto artsDir = project.root().getChildFile("articulations");
  if (!artsDir.exists())
    artsDir.createDirectory();

  std::set<std::string> usedFilenames;
  int imported = 0;

  for (const auto &slot : parsed.slots) {
    const std::string slotName = slot.name.toStdString();
    if (!schemas::matchesArticulationFilters(slotName,
                                             batchInst.articulationInclude,
                                             batchInst.articulationExclude))
      continue;

    schemas::Articulation art;
    art.name = slotName;
    if (const auto it = batchInst.articulationTypeOverrides.find(slotName);
        it != batchInst.articulationTypeOverrides.end())
      art.type = it->second;
    else
      art.type = slot.suggestedType;
    art.prefix = slot.prefix;
    art.patch = project.data().patchYaml;

    if (art.type == schemas::ArticulationType::Legato)
      art.legato = schemas::LegatoConfig{};
    else if (art.type == schemas::ArticulationType::Trill) {
      schemas::LegatoConfig lc;
      lc.holdFirstMs = 15;
      lc.intervals = {2};
      lc.directions = {schemas::LegatoDirection::Up};
      art.legato = lc;
    }

    const bool cc1Locked = measure::prefixSetsController(art.prefix, 1) ||
                           (batchInst.cc1OffForShorts &&
                            art.type == schemas::ArticulationType::Short);
    const bool cc11Locked = measure::prefixSetsController(art.prefix, 11);

    schemas::resetArticulationToProfile(art, profile, batchInst, cc1Locked,
                                        cc11Locked);

    std::string baseKey = measure::sanitiseArticulationKey(art.name);
    if (baseKey.empty())
      baseKey = "articulation";
    std::string fileKey = baseKey;
    int suffix = 2;
    while (!usedFilenames.insert(fileKey).second)
      fileKey = baseKey + "_" + std::to_string(suffix++);

    const auto artFile = artsDir.getChildFile(juce::String(fileKey) + ".yaml");
    io::YamlIO::saveAtomic(artFile, YAML::Node(art));
    ++imported;
  }

  project.refresh();
  project::ProjectIO::save(project);
  out << "[run-one] Imported " << imported
      << " articulation(s) from expression map '"
      << exprFile.getFileName().toStdString() << "'.\n";
}

struct SubprocessResult {
  bool started{false};
  bool timedOut{false};
  bool signaled{false};
  int exitCode{-1};
  int signalNum{0};
  std::string outputTail;
};

#if !JUCE_WINDOWS
void appendBoundedTail(std::string &tail, const char *data, std::size_t len,
                       std::size_t maxBytes) {
  if (len >= maxBytes) {
    tail.assign(data + (len - maxBytes), maxBytes);
    return;
  }
  if (tail.size() + len > maxBytes)
    tail.erase(0, tail.size() + len - maxBytes);
  tail.append(data, len);
}

SubprocessResult runSubprocessWithWatchdog(const juce::StringArray &cmd,
                                           int timeoutMs,
                                           std::ostream *liveOut = nullptr) {
  SubprocessResult res;
  if (cmd.isEmpty())
    return res;

  // If the executable is a path (contains '/'), verify it exists before forking
  // so we report a clean start failure instead of exit code 127.
  const juce::String exe = cmd[0];
  if (exe.containsChar('/') && !juce::File(exe).existsAsFile())
    return res;

  int pipefd[2] = {-1, -1};
  if (::pipe(pipefd) != 0)
    return res;

  std::vector<std::string> argStorage;
  argStorage.reserve(static_cast<std::size_t>(cmd.size()));
  for (const auto &s : cmd)
    argStorage.push_back(s.toStdString());

  std::vector<char *> argv;
  argv.reserve(argStorage.size() + 1);
  for (auto &s : argStorage)
    argv.push_back(s.data());
  argv.push_back(nullptr);

  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipefd[0]);
    ::close(pipefd[1]);
    return res;
  }

  if (pid == 0) {
    // Child process: redirect stdout & stderr to the pipe and exec.
    ::close(pipefd[0]);
    ::dup2(pipefd[1], STDOUT_FILENO);
    ::dup2(pipefd[1], STDERR_FILENO);
    ::close(pipefd[1]);

    ::execvp(argv[0], argv.data());
    ::_exit(127);
  }

  // Parent process: close write end, drain read end non-blockingly while
  // monitoring both process exit and the watchdog deadline.
  ::close(pipefd[1]);
  res.started = true;

  const int flags = ::fcntl(pipefd[0], F_GETFL, 0);
  if (flags >= 0)
    ::fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

  constexpr std::size_t kMaxTailBytes = 8192;
  char buf[4096];

  auto drainPipe = [&](bool &pipeEof) {
    for (;;) {
      const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
      if (n > 0) {
        appendBoundedTail(res.outputTail, buf, static_cast<std::size_t>(n),
                          kMaxTailBytes);
        if (liveOut != nullptr) {
          liveOut->write(buf, static_cast<std::streamsize>(n));
          liveOut->flush();
        }
      } else if (n == 0) {
        pipeEof = true;
        break;
      } else {
        if (errno == EINTR)
          continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
          break;
        pipeEof = true;
        break;
      }
    }
  };

  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  int status = 0;
  bool childReaped = false;
  bool pipeEof = false;

  while (!childReaped) {
    const auto now = std::chrono::steady_clock::now();
    const auto remainingMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
            .count();

    if (remainingMs <= 0) {
      res.timedOut = true;
      ::kill(pid, SIGKILL);
      while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
      }
      childReaped = true;
      drainPipe(pipeEof);
      break;
    }

    if (!pipeEof) {
      struct pollfd pfd{};
      pfd.fd = pipefd[0];
      pfd.events = POLLIN;
      const int sliceMs = static_cast<int>(std::min<int64_t>(remainingMs, 50));
      const int pr = ::poll(&pfd, 1, std::max(1, sliceMs));
      if (pr > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)))
        drainPipe(pipeEof);
    } else {
      const int sleepMs = static_cast<int>(std::min<int64_t>(remainingMs, 20));
      juce::Thread::sleep(std::max(1, sleepMs));
    }

    const pid_t w = ::waitpid(pid, &status, WNOHANG);
    if (w == pid) {
      childReaped = true;
      drainPipe(pipeEof);
    } else if (w < 0 && errno != EINTR) {
      break;
    }
  }

  ::close(pipefd[0]);

  if (!res.timedOut && childReaped) {
    if (WIFEXITED(status)) {
      res.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
      res.signaled = true;
      res.signalNum = WTERMSIG(status);
    }
  }

  return res;
}
#else
SubprocessResult runSubprocessWithWatchdog(const juce::StringArray &cmd,
                                           int timeoutMs,
                                           std::ostream *liveOut = nullptr) {
  (void)liveOut;
  SubprocessResult res;
  juce::ChildProcess child;
  if (!child.start(cmd, 0))
    return res;

  res.started = true;
  if (!child.waitForProcessToFinish(timeoutMs)) {
    child.kill();
    res.timedOut = true;
    return res;
  }

  res.exitCode = static_cast<int>(child.getExitCode());
  return res;
}
#endif

} // namespace

CliArgs parseCliArgs(const std::vector<std::string> &args) {
  CliArgs parsed;
  if (args.empty()) {
    parsed.command = CliCommand::Help;
    return parsed;
  }

  const auto &cmd = args[0];
  if (cmd == "--help" || cmd == "-h" || cmd == "help") {
    parsed.command = CliCommand::Help;
    return parsed;
  }

  if (cmd == "validate") {
    if (args.size() != 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage = "Usage: vstdelayest-cli validate <batch_plan.yaml>";
      return parsed;
    }
    parsed.command = CliCommand::Validate;
    parsed.planPath = args[1];
    return parsed;
  }

  if (cmd == "run-one") {
    parsed.command = CliCommand::RunOne;
    if (args.size() < 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage =
          "Usage: vstdelayest-cli run-one <project-dir> [--plan "
          "<batch_plan.yaml> --id <id>] [--dry-run] [--no-probe]";
      return parsed;
    }
    parsed.projectDir = args[1];

    for (std::size_t i = 2; i < args.size(); ++i) {
      const auto &flag = args[i];
      if (flag == "--dry-run") {
        parsed.dryRun = true;
      } else if (flag == "--no-probe") {
        parsed.noProbe = true;
      } else if (flag == "--sync") {
        parsed.sync = true;
      } else if (flag == "--reprobe") {
        parsed.reprobe = true;
      } else if (flag == "--plan") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--plan requires a file path argument";
          return parsed;
        }
        parsed.planPath = args[++i];
      } else if (flag == "--id") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--id requires an instrument id argument";
          return parsed;
        }
        parsed.instrumentId = args[++i];
      } else {
        parsed.command = CliCommand::Error;
        parsed.errorMessage = "Unknown run-one option: " + flag;
        return parsed;
      }
    }

    if (parsed.planPath.empty() != parsed.instrumentId.empty()) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage = "--plan and --id must be provided together";
      return parsed;
    }
    return parsed;
  }

  if (cmd == "run-batch") {
    parsed.command = CliCommand::RunBatch;
    if (args.size() < 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage =
          "Usage: vstdelayest-cli run-batch <batch_plan.yaml> [options]";
      return parsed;
    }
    parsed.planPath = args[1];

    for (std::size_t i = 2; i < args.size(); ++i) {
      const auto &flag = args[i];
      if (flag == "--retry-failed") {
        parsed.retryFailed = true;
      } else if (flag == "--force") {
        parsed.force = true;
      } else if (flag == "--dry-run") {
        parsed.dryRun = true;
      } else if (flag == "--no-probe") {
        parsed.noProbe = true;
      } else if (flag == "--max-priority") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--max-priority requires an integer (1..4)";
          return parsed;
        }
        int val = 0;
        if (!parseIntStrict(args[++i], val) || val < 1 || val > 4) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--max-priority must be an integer in 1..4";
          return parsed;
        }
        parsed.maxPriority = val;
      } else if (flag == "--timeout-min") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-min requires a positive integer";
          return parsed;
        }
        int val = 0;
        if (!parseIntStrict(args[++i], val) || val <= 0) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-min must be a positive integer";
          return parsed;
        }
        parsed.timeoutMin = val;
      } else if (flag == "--timeout-sec") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-sec requires a positive number";
          return parsed;
        }
        double val = 0.0;
        if (!parseDoubleStrict(args[++i], val) || val <= 0.0) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-sec must be a positive number";
          return parsed;
        }
        parsed.timeoutSec = val;
      } else if (flag == "--only") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--only requires a comma-separated list of ids";
          return parsed;
        }
        parsed.onlyIds = splitCommaList(args[++i]);
        if (parsed.onlyIds.empty()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--only list must not be empty";
          return parsed;
        }
      } else if (flag == "--cli-bin") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--cli-bin requires an executable path";
          return parsed;
        }
        parsed.cliBin = args[++i];
      } else {
        parsed.command = CliCommand::Error;
        parsed.errorMessage = "Unknown run-batch option: " + flag;
        return parsed;
      }
    }
    return parsed;
  }

  if (cmd == "report") {
    parsed.command = CliCommand::Report;
    if (args.size() < 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage =
          "Usage: vstdelayest-cli report <batch_plan.yaml> [--out <path>]";
      return parsed;
    }
    parsed.planPath = args[1];

    for (std::size_t i = 2; i < args.size(); ++i) {
      const auto &flag = args[i];
      if (flag == "--out" || flag == "-o") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--out requires an output file path";
          return parsed;
        }
        parsed.outPath = args[++i];
      } else {
        parsed.command = CliCommand::Error;
        parsed.errorMessage = "Unknown report option: " + flag;
        return parsed;
      }
    }
    return parsed;
  }

  if (cmd == "reanalyze") {
    parsed.command = CliCommand::Reanalyze;
    if (args.size() < 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage =
          "Usage: vstdelayest-cli reanalyze <batch_plan.yaml> [--only id1,id2] "
          "[--force] [--out <path>]";
      return parsed;
    }
    parsed.planPath = args[1];

    for (std::size_t i = 2; i < args.size(); ++i) {
      const auto &flag = args[i];
      if (flag == "--force") {
        parsed.force = true;
      } else if (flag == "--out" || flag == "-o") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--out requires an output file path";
          return parsed;
        }
        parsed.outPath = args[++i];
      } else if (flag == "--only") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage =
              "--only requires a comma-separated list of instrument ids";
          return parsed;
        }
        std::stringstream ss(args[++i]);
        std::string token;
        while (std::getline(ss, token, ','))
          if (!token.empty())
            parsed.onlyIds.push_back(token);
      } else {
        parsed.command = CliCommand::Error;
        parsed.errorMessage = "Unknown reanalyze option: " + flag;
        return parsed;
      }
    }
    return parsed;
  }

  if (cmd == "sync") {
    parsed.command = CliCommand::Sync;
    if (args.size() < 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage =
          "Usage: vstdelayest-cli sync <batch_plan.yaml> [--only id1,id2] "
          "[--dry-run] [--reprobe] [--no-probe] [--timeout-min M]";
      return parsed;
    }
    parsed.planPath = args[1];

    for (std::size_t i = 2; i < args.size(); ++i) {
      const auto &flag = args[i];
      if (flag == "--dry-run") {
        parsed.dryRun = true;
      } else if (flag == "--reprobe") {
        parsed.reprobe = true;
      } else if (flag == "--no-probe") {
        parsed.noProbe = true;
      } else if (flag == "--timeout-min") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-min requires a positive integer";
          return parsed;
        }
        int val = 0;
        if (!parseIntStrict(args[++i], val) || val <= 0) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-min must be a positive integer";
          return parsed;
        }
        parsed.timeoutMin = val;
      } else if (flag == "--timeout-sec") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-sec requires a positive number";
          return parsed;
        }
        double val = 0.0;
        if (!parseDoubleStrict(args[++i], val) || val <= 0.0) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--timeout-sec must be a positive number";
          return parsed;
        }
        parsed.timeoutSec = val;
      } else if (flag == "--only") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--only requires a comma-separated list of ids";
          return parsed;
        }
        parsed.onlyIds = splitCommaList(args[++i]);
        if (parsed.onlyIds.empty()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--only list must not be empty";
          return parsed;
        }
      } else if (flag == "--cli-bin") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--cli-bin requires an executable path";
          return parsed;
        }
        parsed.cliBin = args[++i];
      } else {
        parsed.command = CliCommand::Error;
        parsed.errorMessage = "Unknown sync option: " + flag;
        return parsed;
      }
    }
    return parsed;
  }

  if (cmd == "suggest") {
    parsed.command = CliCommand::Suggest;
    if (args.size() < 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage =
          "Usage: vstdelayest-cli suggest <batch_plan.yaml> [--only id1,id2] "
          "[--apply-safe]";
      return parsed;
    }
    parsed.planPath = args[1];

    for (std::size_t i = 2; i < args.size(); ++i) {
      const auto &flag = args[i];
      if (flag == "--apply-safe") {
        parsed.applySafe = true;
      } else if (flag == "--only") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage =
              "--only requires a comma-separated list of instrument ids";
          return parsed;
        }
        parsed.onlyIds = splitCommaList(args[++i]);
        if (parsed.onlyIds.empty()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage = "--only list must not be empty";
          return parsed;
        }
      } else {
        parsed.command = CliCommand::Error;
        parsed.errorMessage = "Unknown suggest option: " + flag;
        return parsed;
      }
    }
    return parsed;
  }

  if (cmd == "probe-velocity") {
    parsed.command = CliCommand::ProbeVelocity;
    if (args.size() < 2) {
      parsed.command = CliCommand::Error;
      parsed.errorMessage = "Usage: vstdelayest-cli probe-velocity "
                            "<project-dir> [--only art1,art2] [--force]";
      return parsed;
    }
    parsed.projectDir = args[1];
    for (std::size_t i = 2; i < args.size(); ++i) {
      const auto &flag = args[i];
      if (flag == "--force") {
        parsed.force = true;
      } else if (flag == "--only") {
        if (i + 1 >= args.size()) {
          parsed.command = CliCommand::Error;
          parsed.errorMessage =
              "--only requires comma-separated articulation names";
          return parsed;
        }
        std::stringstream ss(args[++i]);
        std::string tok;
        while (std::getline(ss, tok, ',')) {
          if (!tok.empty())
            parsed.onlyIds.push_back(tok);
        }
      } else {
        parsed.command = CliCommand::Error;
        parsed.errorMessage = "Unknown probe-velocity option: " + flag;
        return parsed;
      }
    }
    return parsed;
  }

  parsed.command = CliCommand::Error;
  parsed.errorMessage = "Unknown command: " + cmd;
  return parsed;
}

void printUsage(std::ostream &out) {
  out << "vstdelayest-cli — Headless VST Delay Estimator & Crash-Proof Batch "
         "Runner\n\n"
      << "Usage:\n"
      << "  vstdelayest-cli --help | help\n"
      << "  vstdelayest-cli validate <batch_plan.yaml>\n"
      << "  vstdelayest-cli run-one <project-dir> [--plan <batch_plan.yaml> "
         "--id <id>] [--dry-run] [--no-probe] [--sync] [--reprobe]\n"
      << "  vstdelayest-cli run-batch <batch_plan.yaml> [--max-priority N] "
         "[--retry-failed] [--force]\n"
      << "                            [--timeout-min M] [--only id1,id2] "
         "[--dry-run]\n"
      << "                            [--no-probe] [--cli-bin <path>]\n"
      << "  vstdelayest-cli sync <batch_plan.yaml> [--only id1,id2] "
         "[--dry-run] [--reprobe] [--no-probe]\n"
      << "                       [--timeout-min M] [--cli-bin <path>]\n"
      << "  vstdelayest-cli report <batch_plan.yaml> [--out "
         "<master_report.html>]\n"
      << "  vstdelayest-cli reanalyze <batch_plan.yaml> [--only id1,id2] "
         "[--force] [--out <master_report.html>]\n"
      << "  vstdelayest-cli suggest <batch_plan.yaml> [--only id1,id2] "
         "[--apply-safe]\n";
}

juce::File resolveProjectDir(const schemas::BatchPlan &plan,
                             const schemas::BatchInstrument &inst,
                             const juce::File &planFile) {
  const juce::String raw(inst.projectDir);
  if (juce::File::isAbsolutePath(raw))
    return juce::File(raw);

  const auto planDir = planFile.getParentDirectory();
  if (!plan.outputRoot.empty()) {
    const auto root = resolveRelativePath(plan.outputRoot, planDir);
    return root.getChildFile(raw);
  }
  return planDir.getChildFile(raw);
}

schemas::InstrumentSummary
analyzeAndSummarizeRun(project::Project &project, const juce::File &runDir,
                       const schemas::BatchInstrument *batchInst,
                       double durationSec, const juce::File &reportHtml,
                       const std::string &pluginName) {
  auto toRelativeIfInside = [](const juce::File &target,
                               const juce::File &base) -> std::string {
    if (target == base)
      return ".";
    if (target.isAChildOf(base))
      return target.getRelativePathFrom(base).replaceCharacter('\\', '/').toStdString();
    return target.getFullPathName().toStdString();
  };

  schemas::InstrumentSummary summary;
  summary.status = schemas::BatchItemStatus::Done;
  summary.runDir = toRelativeIfInside(runDir, project.root());
  summary.reportHtml = toRelativeIfInside(reportHtml, project.root());
  summary.durationSec = durationSec;
  summary.pluginName = pluginName;
  summary.completedUtc = nowUtcIso();

  if (batchInst != nullptr) {
    summary.id = batchInst->id;
    summary.library = batchInst->library;
    summary.instrument = batchInst->instrument;
    if (summary.pluginName.empty())
      summary.pluginName = batchInst->pluginName;
  } else {
    summary.id = project.root().getFileName().toStdString();
    summary.instrument = project.data().name;
  }

  const auto manifestFile = runDir.getChildFile("manifest.yaml");
  if (!manifestFile.existsAsFile())
    throw std::runtime_error("manifest.yaml not found in " +
                             runDir.getFullPathName().toStdString());

  const auto manifest = io::YamlIO::load(manifestFile).as<schemas::Manifest>();

  struct ArtEntry {
    juce::File file;
    schemas::Articulation art;
  };

  std::vector<std::string> orderedKeys;
  std::unordered_map<std::string, ArtEntry> byKey;

  for (const auto &f : project.articulationFiles()) {
    try {
      auto art = io::YamlIO::load(f).as<schemas::Articulation>();
      if (art.name.empty())
        art.name = f.getFileNameWithoutExtension().toStdString();
      if (batchInst != nullptr &&
          !schemas::matchesArticulationFilters(art.name,
                                               batchInst->articulationInclude,
                                               batchInst->articulationExclude)) {
        continue;
      }
      const auto key = measure::sanitiseArticulationKey(art.name);
      if (byKey.find(key) == byKey.end())
        orderedKeys.push_back(key);
      byKey[key] = ArtEntry{f, std::move(art)};
    } catch (...) {
      // Skip unreadable articulation YAML
    }
  }

  std::unordered_map<std::string, std::vector<analysis::ArticulationSample>>
      samplesByKey;
  std::unordered_map<std::string, std::vector<analysis::ArticulationSample>>
      legatoAttackSamplesByKey;
  std::unordered_map<std::string, int> totalCellsByKey;
  std::unordered_map<std::string, std::vector<double>> yinConfByKey;

  for (const auto &cell : manifest.cells) {
    const auto parsed = measure::parseCellId(cell.cellId);
    if (!parsed.has_value() || parsed->warmup)
      continue;

    const auto artIt = byKey.find(parsed->articulationKey);
    if (artIt == byKey.end())
      continue;

    if (cell.status == schemas::CellStatus::Pruned)
      continue;

    ++totalCellsByKey[parsed->articulationKey];

    if (cell.status != schemas::CellStatus::Done)
      continue;

    const auto featPath = runDir.getChildFile(cell.featuresPath);
    const auto metrics = analysis::readCellFeatures(featPath);
    if (!metrics.has_value() || analysis::isSilentCell(*metrics))
      continue;

    if (artIt->second.art.type == schemas::ArticulationType::Legato) {
      if (const auto atkVal =
              analysis::pickLegatoAttackMetric(artIt->second.art, *metrics);
          atkVal.has_value()) {
        analysis::ArticulationSample atkSample;
        atkSample.velocity = parsed->velocity;
        atkSample.ms = *atkVal;
        atkSample.midiNote = parsed->startNote.value_or(parsed->note);
        atkSample.cc1 = parsed->cc1;
        atkSample.cc11 = parsed->cc11;
        atkSample.postAttackPitchConfidence =
            metrics->postAttackPitchConfidence;
        atkSample.repetition = parsed->repetition;
        atkSample.cellId = cell.cellId;
        atkSample.detectorMs = metrics->sustainOnsetByDetector;
        legatoAttackSamplesByKey[parsed->articulationKey].push_back(atkSample);
      }
    }

    const auto val = analysis::pickPrimaryMetric(artIt->second.art, *metrics);
    if (!val.has_value())
      continue;

    analysis::ArticulationSample sample;
    sample.velocity = parsed->velocity;
    sample.ms = *val;
    sample.midiNote = parsed->note;
    sample.startMidiNote = parsed->startNote;
    sample.cc1 = parsed->cc1;
    sample.cc11 = parsed->cc11;
    sample.postAttackPitchConfidence = metrics->postAttackPitchConfidence;
    sample.timeToSilenceMs = metrics->timeToSilenceMs;
    sample.repetition = parsed->repetition;
    sample.cellId = cell.cellId;
    switch (artIt->second.art.type) {
      case schemas::ArticulationType::Short:
        sample.detectorMs = metrics->onsetByDetector;
        break;
      case schemas::ArticulationType::Legato:
        sample.detectorMs = metrics->legatoOnsetByDetector;
        break;
      case schemas::ArticulationType::Sustain:
      case schemas::ArticulationType::Trill:
      case schemas::ArticulationType::FromPrefix:
        sample.detectorMs = metrics->sustainOnsetByDetector;
        break;
    }

    if (metrics->postAttackPitchConfidence.has_value())
      yinConfByKey[parsed->articulationKey].push_back(
          *metrics->postAttackPitchConfidence);

    samplesByKey[parsed->articulationKey].push_back(sample);
  }

  // Load velocity_zones.yaml (runDir first, falling back to project root) so
  // velocity-tiered summary layers carry their detected MIDI [min, max] bounds
  // and suggestions can inspect probe profiles (S6).
  std::unordered_map<std::string, std::vector<measure::VelocityZoneBand>>
      zonesByKey;
  std::unordered_map<std::string, std::vector<measure::VelocityZoneBand>>
      attackZonesByKey;
  std::unordered_map<std::string, measure::VelocityZoneProfile>
      velocityProfileByKey;
  {
    auto vzFile = runDir.getChildFile("velocity_zones.yaml");
    if (!vzFile.existsAsFile())
      vzFile = project.root().getChildFile("velocity_zones.yaml");
    if (vzFile.existsAsFile()) {
      for (const auto &prof : measure::loadVelocityZonesFile(vzFile)) {
        if (prof.zones.size() >= 2)
          zonesByKey[prof.articulationKey] = prof.zones;
        if (prof.attackZones.size() >= 2)
          attackZonesByKey[prof.articulationKey] = prof.attackZones;
        if (!prof.articulationKey.empty())
          velocityProfileByKey[prof.articulationKey] = prof;
      }
    }
  }

  // Load cc1_zones.yaml (runDir first, falling back to project root) so
  // CC1-dependent summary layers carry their detected MIDI [min, max] bounds.
  std::unordered_map<std::string, std::vector<measure::Cc1ZoneBand>>
      cc1ZonesByKey;
  std::unordered_map<std::string, std::vector<measure::Cc1ZoneBand>>
      attackCc1ZonesByKey;
  {
    auto czFile = runDir.getChildFile("cc1_zones.yaml");
    if (!czFile.existsAsFile())
      czFile = project.root().getChildFile("cc1_zones.yaml");
    if (czFile.existsAsFile()) {
      for (const auto &prof : measure::loadCc1ZonesFile(czFile)) {
        if (prof.zones.size() >= 2)
          cc1ZonesByKey[prof.articulationKey] = prof.zones;
        if (prof.attackZones.size() >= 2)
          attackCc1ZonesByKey[prof.articulationKey] = prof.attackZones;
      }
    }
  }

  auto buildCc1Layers =
      [&](const std::string &artKey,
          const std::vector<analysis::ArticulationSample> &samps,
          const analysis::ArticulationAggregate &agg,
          bool isLegatoAttack = false)
      -> std::vector<schemas::Cc1LayerSummary> {
    std::vector<schemas::Cc1LayerSummary> layers;
    if (!agg.hasDistinctCc1)
      return layers;

    std::map<int, std::vector<analysis::ArticulationSample>> byCc1;
    for (const auto &s : samps) {
      if (s.cc1.has_value() && *s.cc1 >= 0)
        byCc1[*s.cc1].push_back(s);
    }
    if (byCc1.size() < 2)
      return layers;

    const auto &zMap = isLegatoAttack ? attackCc1ZonesByKey : cc1ZonesByKey;
    const auto zIt = zMap.find(artKey);

    // When probed CC1 zones exist, emit ONE merged layer per zone so multiple
    // measured CC1 values falling inside the same zone never produce duplicate
    // range rows.
    if (zIt != zMap.end() && zIt->second.size() >= 2) {
      layers.reserve(zIt->second.size());
      for (const auto &band : zIt->second) {
        std::vector<int> matchedCc1s;
        std::vector<analysis::ArticulationSample> zoneSamples;
        for (const auto &[ccVal, group] : byCc1) {
          if (ccVal >= band.minCc1 && ccVal <= band.maxCc1) {
            matchedCc1s.push_back(ccVal);
            zoneSamples.insert(zoneSamples.end(), group.begin(), group.end());
          }
        }
        if (zoneSamples.empty())
          continue;
        const auto subAgg = analysis::aggregateArticulationSamples(zoneSamples);
        if (subAgg.totalN <= 0)
          continue;
        schemas::Cc1LayerSummary cl;
        cl.cc1 = matchedCc1s[matchedCc1s.size() / 2];
        cl.minCc1 = band.minCc1;
        cl.maxCc1 = band.maxCc1;
        cl.recommendedTrackDelayMs =
            -static_cast<int>(std::lround(subAgg.overallMedianMs));
        cl.medianMs = subAgg.overallMedianMs;
        cl.ciLowMs = subAgg.overallCi95LowMs;
        cl.ciHighMs = subAgg.overallCi95HighMs;
        cl.iqrMs = subAgg.overallIqrMs();
        cl.nValid = subAgg.totalN;
        layers.push_back(cl);
      }
      if (layers.size() >= 2)
        return layers;
      layers.clear();
    }

    for (const auto &[ccVal, group] : byCc1) {
      const auto subAgg = analysis::aggregateArticulationSamples(group);
      if (subAgg.totalN <= 0)
        continue;
      schemas::Cc1LayerSummary cl;
      cl.cc1 = ccVal;
      cl.recommendedTrackDelayMs =
          -static_cast<int>(std::lround(subAgg.overallMedianMs));
      cl.medianMs = subAgg.overallMedianMs;
      cl.ciLowMs = subAgg.overallCi95LowMs;
      cl.ciHighMs = subAgg.overallCi95HighMs;
      cl.iqrMs = subAgg.overallIqrMs();
      cl.nValid = subAgg.totalN;
      layers.push_back(cl);
    }
    return layers;
  };

  auto buildVelocityLayers = [&](const std::string &artKey,
                                 const std::vector<analysis::ArticulationSample> &samps,
                                 const analysis::ArticulationAggregate &agg,
                                 const analysis::Recommendation &rec,
                                 bool isLegatoAttack = false)
      -> std::vector<schemas::VelocityLayerSummary> {
    std::vector<schemas::VelocityLayerSummary> layers;
    if (agg.perVelocity.size() < 2)
      return layers;

    const auto &zMap =
        (isLegatoAttack && attackZonesByKey.count(artKey) > 0)
            ? attackZonesByKey
            : zonesByKey;
    const auto zIt = zMap.find(artKey);

    // When probed velocity zones exist, emit ONE merged layer per zone so
    // multiple measured velocities falling in the same zone (e.g. a Legato
    // Transition with 2 zones measured at the 4 velocities required by its
    // 4-zone Legato Attack) never produce duplicate range rows.
    if (zIt != zMap.end() && zIt->second.size() >= 2) {
      layers.reserve(zIt->second.size());
      for (const auto &band : zIt->second) {
        std::vector<const analysis::VelocityBucket *> matchedBuckets;
        for (const auto &vb : agg.perVelocity) {
          if (vb.n > 0 && vb.velocity >= band.minVelocity &&
              vb.velocity <= band.maxVelocity)
            matchedBuckets.push_back(&vb);
        }
        if (matchedBuckets.empty())
          continue;

        schemas::VelocityLayerSummary vl;
        vl.minVelocity = band.minVelocity;
        vl.maxVelocity = band.maxVelocity;

        if (matchedBuckets.size() == 1) {
          const auto &vb = *matchedBuckets.front();
          vl.velocity = vb.velocity;
          const auto dit =
              rec.recommendedTrackDelayMsByVelocity.find(vb.velocity);
          vl.recommendedTrackDelayMs =
              (dit != rec.recommendedTrackDelayMsByVelocity.end())
                  ? dit->second
                  : -static_cast<int>(std::lround(vb.medianMs));
          vl.medianMs = vb.medianMs;
          vl.ciLowMs = vb.ci95LowMs;
          vl.ciHighMs = vb.ci95HighMs;
          vl.iqrMs = vb.iqrMs();
          vl.nValid = vb.n;
        } else {
          std::vector<analysis::ArticulationSample> zoneSamples;
          for (const auto &s : samps) {
            if (s.velocity >= band.minVelocity &&
                s.velocity <= band.maxVelocity)
              zoneSamples.push_back(s);
          }
          if (zoneSamples.empty())
            continue;
          const auto subAgg =
              analysis::aggregateArticulationSamples(zoneSamples);
          vl.velocity = matchedBuckets[matchedBuckets.size() / 2]->velocity;
          vl.recommendedTrackDelayMs =
              -static_cast<int>(std::lround(subAgg.overallMedianMs));
          vl.medianMs = subAgg.overallMedianMs;
          vl.ciLowMs = subAgg.overallCi95LowMs;
          vl.ciHighMs = subAgg.overallCi95HighMs;
          vl.iqrMs = subAgg.overallIqrMs();
          vl.nValid = subAgg.totalN;
        }

        for (const auto &zc : agg.zoneComparisons) {
          if ((zc.minVelocity == band.minVelocity &&
               zc.maxVelocity == band.maxVelocity) ||
              (zc.velocity >= band.minVelocity &&
               zc.velocity <= band.maxVelocity)) {
            vl.velocity = zc.velocity;
            vl.distinctness = analysis::toString(zc.distinctness);
            vl.isPrimary = zc.isPrimary;
            break;
          }
        }
        layers.push_back(vl);
      }
      if (layers.size() < 2)
        layers.clear();
      return layers;
    }

    layers.reserve(agg.perVelocity.size());
    for (const auto &vb : agg.perVelocity) {
      if (vb.n <= 0)
        continue;
      schemas::VelocityLayerSummary vl;
      vl.velocity = vb.velocity;
      const auto dit = rec.recommendedTrackDelayMsByVelocity.find(vb.velocity);
      vl.recommendedTrackDelayMs =
          (dit != rec.recommendedTrackDelayMsByVelocity.end())
              ? dit->second
              : -static_cast<int>(std::lround(vb.medianMs));
      vl.medianMs = vb.medianMs;
      vl.ciLowMs = vb.ci95LowMs;
      vl.ciHighMs = vb.ci95HighMs;
      vl.iqrMs = vb.iqrMs();
      vl.nValid = vb.n;
      for (const auto &zc : agg.zoneComparisons) {
        if (zc.velocity == vb.velocity) {
          vl.distinctness = analysis::toString(zc.distinctness);
          vl.isPrimary = zc.isPrimary;
          break;
        }
      }
      layers.push_back(vl);
    }
    return layers;
  };

  auto zoneBoundsForKey =
      [&](const std::string &artKey, bool isLegatoAttack = false)
      -> std::vector<analysis::VelocityZoneBound> {
    std::vector<analysis::VelocityZoneBound> bounds;
    const auto &zMap =
        (isLegatoAttack && attackZonesByKey.count(artKey) > 0)
            ? attackZonesByKey
            : zonesByKey;
    if (const auto zIt = zMap.find(artKey); zIt != zMap.end()) {
      bounds.reserve(zIt->second.size());
      for (const auto &band : zIt->second)
        bounds.push_back({band.minVelocity, band.maxVelocity});
    }
    return bounds;
  };

  auto populateWpASummaryFields =
      [](schemas::ArticulationSummary &dst,
         const analysis::ArticulationAggregate &agg,
         const analysis::Recommendation &rec) {
        dst.pooledMedianMs = agg.pooledMedianMs;
        dst.pooledTrackDelayMs = rec.pooledTrackDelayMs;
        dst.pooledCiLowMs = agg.overallCi95LowMs;
        dst.pooledCiHighMs = agg.overallCi95HighMs;
        dst.headlineBasis =
            (rec.headlineBasis == analysis::HeadlineBasis::PrimaryVelocityZone)
                ? "velocity_zone"
                : "pooled";
        if (rec.headlineZoneMinVelocity.has_value() &&
            rec.headlineZoneMaxVelocity.has_value()) {
          dst.headlineZoneMin = *rec.headlineZoneMinVelocity;
          dst.headlineZoneMax = *rec.headlineZoneMaxVelocity;
        }
        dst.uniqueN = agg.uniqueN;
        dst.repetitionGroups = agg.repetitionGroupCount;
        dst.identicalRepetitionGroups = agg.identicalRepetitionGroups;
        dst.stratification = agg.stratificationLabel;
        dst.pooledOutlierCountForReference = agg.pooledOutlierCountForReference;
      };

  // Load adaptive_repetitions.yaml if present (WP C).
  const auto adaptiveStatesByName = measure::loadAdaptiveRepetitionsFile(
      runDir.getChildFile("adaptive_repetitions.yaml"));

  auto buildAdaptiveSummary = [&](const std::string &artName)
      -> std::optional<schemas::AdaptiveRepetitionsSummary> {
    const auto it = adaptiveStatesByName.find(artName);
    if (it == adaptiveStatesByName.end())
      return std::nullopt;
    const auto &st = it->second;
    if (st.decision == measure::RepDecision::Disabled)
      return std::nullopt;
    schemas::AdaptiveRepetitionsSummary s;
    s.decision = measure::toString(st.decision);
    s.pilotBursts = st.pilotSeen;
    s.pilotIdentical = st.pilotIdentical;
    s.spotChecks = st.spotChecks;
    s.spotCheckFailures = st.spotCheckFailures;
    s.prunedCells = st.pruned;
    s.attackSpreadMedianMs = measure::medianAttackSpreadMs(st);
    return s;
  };

  auto convertSuggestions = [](const std::vector<analysis::Suggestion> &src)
      -> std::vector<schemas::SuggestionSummary> {
    std::vector<schemas::SuggestionSummary> out;
    out.reserve(src.size());
    for (const auto &s : src) {
      schemas::SuggestionSummary ss;
      ss.id = s.id;
      ss.severity = analysis::toString(s.severity);
      ss.confidence = analysis::toString(s.confidence);
      ss.autoApplicable = s.autoApplicable;
      ss.title = s.title;
      ss.detail = s.detail;
      ss.evidence = s.evidence;
      ss.action = s.action;
      ss.cells = s.cellIds;
      out.push_back(std::move(ss));
    }
    return out;
  };

  std::unordered_map<std::string, std::string> polyphonicWarningByKey;
  {
    const auto polyFile = runDir.getChildFile("polyphonic_legato.yaml");
    if (polyFile.existsAsFile()) {
      try {
        const auto node = io::YamlIO::load(polyFile);
        if (node && node.IsMap()) {
          for (const auto &kv : node)
            polyphonicWarningByKey[kv.first.as<std::string>()] =
                kv.second.as<std::string>();
        }
      } catch (...) {
      }
    }
  }

  const int projDefaultReps = project.data().measurementDefaults.repetitions;

  for (const auto &key : orderedKeys) {
    const auto &entry = byKey.at(key);
    const auto zBounds = zoneBoundsForKey(key);
    std::optional<double> attackRowIdenticalShare;

    // For Legato articulations, emit a dedicated "Legato Attack" (phrase start)
    // row ahead of "Legato Transition" (connected notes) so master_report.html
    // matches the per-instrument report breakdown.
    if (entry.art.type == schemas::ArticulationType::Legato) {
      if (const auto atkIt = legatoAttackSamplesByKey.find(key);
          atkIt != legatoAttackSamplesByKey.end() && !atkIt->second.empty()) {
        schemas::ArticulationSummary atkSum;
        atkSum.name = entry.art.name;
        atkSum.type = schemas::ArticulationType::Legato;
        atkSum.typeLabel = "Legato Attack";
        atkSum.detector =
            entry.art.sustainOnset.has_value()
                ? entry.art.sustainOnset->kind
                : std::string(schemas::kDefaultSustainOnsetDetector);
        atkSum.nTotal = totalCellsByKey[key];
        if (entry.art.roundRobin.has_value())
          atkSum.rrCount = entry.art.roundRobin->count;

        const auto atkBounds = zoneBoundsForKey(key, /*isLegatoAttack*/ true);
        const auto atkAgg =
            analysis::aggregateArticulationSamples(atkIt->second, 10.0, atkBounds);
        const auto atkRec = analysis::computeRecommendation(
            atkAgg, {}, schemas::ArticulationType::Sustain, atkSum.detector);

        if (atkAgg.repetitionGroupCount > 0) {
          attackRowIdenticalShare =
              static_cast<double>(atkAgg.identicalRepetitionGroups) /
              static_cast<double>(atkAgg.repetitionGroupCount);
        }

        atkSum.medianMs =
            (atkRec.headlineBasis ==
             analysis::HeadlineBasis::PrimaryVelocityZone)
                ? atkAgg.primaryZoneMedianMs
                : atkAgg.overallMedianMs;
        atkSum.recommendedTrackDelayMs = atkRec.recommendedTrackDelayMs;
        atkSum.ciLowMs = atkRec.ci95LowMs;
        atkSum.ciHighMs = atkRec.ci95HighMs;
        atkSum.iqrMs = atkAgg.overallIqrMs();
        atkSum.velocityTiered = atkAgg.velocityTiered;
        atkSum.withinVelocityIqrMs = atkAgg.withinVelocityIqrMs;
        atkSum.velocityTrackDelaysMs = atkRec.recommendedTrackDelayMsByVelocity;
        if (atkAgg.velocityTiered)
          atkSum.velocityLayers = buildVelocityLayers(
              key, atkIt->second, atkAgg, atkRec, /*isLegatoAttack*/ true);
        atkSum.cc1Layers =
            buildCc1Layers(key, atkIt->second, atkAgg, /*isLegatoAttack*/ true);
        atkSum.nValid = atkAgg.totalN;
        atkSum.warnings = atkRec.warnings;
        populateWpASummaryFields(atkSum, atkAgg, atkRec);

        analysis::SuggestionInput atkSin;
        atkSin.art = &entry.art;
        atkSin.isLegatoAttackRow = true;
        atkSin.activeDetector = atkSum.detector;
        atkSin.samples = &atkIt->second;
        atkSin.agg = &atkAgg;
        atkSin.rec = &atkRec;
        atkSin.medianPitchConfidence = atkAgg.medianPitchConfidence;
        atkSin.defaultRepetitions = projDefaultReps;
        atkSum.suggestions =
            convertSuggestions(analysis::computeSuggestions(atkSin));

        if (atkSum.nValid > 0) {
          try {
            analysis::writeBackAttackRecommendation(entry.file, atkRec);
          } catch (...) {
            atkSum.warnings.push_back(
                "Failed to write attack recommendation back to articulation YAML");
          }
        }

        summary.articulations.push_back(std::move(atkSum));
      }
    }

    schemas::ArticulationSummary as;
    as.name = entry.art.name;
    as.type = entry.art.type;
    if (entry.art.type == schemas::ArticulationType::Legato)
      as.typeLabel = "Legato Transition";
    as.detector = effectiveDetectorName(entry.art);
    as.nTotal = totalCellsByKey[key];
    if (entry.art.type == schemas::ArticulationType::Legato
        && entry.art.roundRobinTransition.has_value())
      as.rrCount = entry.art.roundRobinTransition->count;
    else if (entry.art.roundRobin.has_value())
      as.rrCount = entry.art.roundRobin->count;

    if (const auto confIt = yinConfByKey.find(key);
        confIt != yinConfByKey.end() && !confIt->second.empty()) {
      double sum = 0.0;
      for (const double c : confIt->second)
        sum += c;
      as.meanYinConfidence = sum / static_cast<double>(confIt->second.size());
    }

    const auto it = samplesByKey.find(key);
    if (it != samplesByKey.end() && !it->second.empty()) {
      const auto agg =
          analysis::aggregateArticulationSamples(it->second, 10.0, zBounds);
      const auto rec =
          analysis::computeRecommendation(agg, {}, entry.art.type, as.detector);

      as.medianMs =
          (rec.headlineBasis == analysis::HeadlineBasis::PrimaryVelocityZone)
              ? agg.primaryZoneMedianMs
              : agg.overallMedianMs;
      as.recommendedTrackDelayMs = rec.recommendedTrackDelayMs;
      as.ciLowMs = rec.ci95LowMs;
      as.ciHighMs = rec.ci95HighMs;
      as.iqrMs = agg.overallIqrMs();
      as.velocityTiered = agg.velocityTiered;
      as.withinVelocityIqrMs = agg.withinVelocityIqrMs;
      as.velocityTrackDelaysMs = rec.recommendedTrackDelayMsByVelocity;
      if (agg.velocityTiered)
        as.velocityLayers = buildVelocityLayers(key, it->second, agg, rec);
      as.cc1Layers = buildCc1Layers(key, it->second, agg);
      as.nValid = agg.totalN;
      as.warnings = rec.warnings;
      populateWpASummaryFields(as, agg, rec);
      as.adaptiveRepetitions = buildAdaptiveSummary(entry.art.name);

      analysis::SuggestionInput sin;
      sin.art = &entry.art;
      sin.isLegatoAttackRow = false;
      sin.activeDetector = as.detector;
      sin.samples = &it->second;
      sin.agg = &agg;
      sin.rec = &rec;
      if (const auto vpIt = velocityProfileByKey.find(key);
          vpIt != velocityProfileByKey.end())
        sin.velocityProbe = &vpIt->second;
      sin.medianPitchConfidence = agg.medianPitchConfidence;
      sin.attackRowIdenticalShare = attackRowIdenticalShare;
      sin.defaultRepetitions = projDefaultReps;
      sin.adaptiveRepetitionsReduced =
          as.adaptiveRepetitions.has_value() &&
          as.adaptiveRepetitions->decision == "reduced";
      as.suggestions = convertSuggestions(analysis::computeSuggestions(sin));

      if (const auto pit = polyphonicWarningByKey.find(key);
          pit != polyphonicWarningByKey.end()) {
        as.warnings.push_back(pit->second);
        schemas::SuggestionSummary polySg;
        polySg.id = "polyphonic_legato";
        polySg.severity = "warn";
        polySg.confidence = "high";
        polySg.autoApplicable = false;
        polySg.title = "Polyphonic patch classified as legato — switch type to sustain";
        polySg.detail = pit->second;
        as.suggestions.insert(as.suggestions.begin(), std::move(polySg));
      }

      for (const auto &w : agg.axisSpreadWarnings) {
        if (w.axis == "legato_direction") {
          as.upDownSpreadMs = w.spreadMs;
          break;
        }
      }

      if (as.nValid > 0) {
        try {
          analysis::writeBackRecommendation(entry.file, rec);
        } catch (...) {
          as.warnings.push_back(
              "Failed to write recommendation back to articulation YAML");
        }
      }
    }

    summary.articulations.push_back(std::move(as));
  }

  return summary;
}

/** Probe whether a single articulation currently produces audible audio. */
bool probeArticulationAudible(hosting::HostedPluginManager &manager,
                              std::uint32_t pluginId,
                              const schemas::Articulation &art,
                              const std::set<int> &excludedNotes,
                              int sampleRate, int blockSize) {
  juce::MidiBuffer midi;
  const int noteStart = measure::appendPrefix(midi, art, 0, sampleRate);
  constexpr int ch = 1;
  if (!measure::prefixSetsController(art.prefix, 1))
    midi.addEvent(juce::MidiMessage::controllerEvent(ch, 1, 80), noteStart);
  if (!measure::prefixSetsController(art.prefix, 11))
    midi.addEvent(juce::MidiMessage::controllerEvent(ch, 11, 127), noteStart);

  // Trigger a small spread chord so low, mid, and high instruments all respond.
  static constexpr int kProbeNotes[] = {36, 48, 60, 72};
  const int noteDur =
      std::max(1, static_cast<int>(std::lround(0.18 * sampleRate)));
  bool anyAdded = false;
  for (const int n : kProbeNotes) {
    if (excludedNotes.count(n) > 0)
      continue;
    midi.addEvent(
        juce::MidiMessage::noteOn(ch, n, static_cast<juce::uint8>(100)),
        noteStart);
    midi.addEvent(juce::MidiMessage::noteOff(ch, n), noteStart + noteDur);
    anyAdded = true;
  }
  if (!anyAdded)
    return true;

  const int totalSamples =
      noteStart + noteDur +
      std::max(1, static_cast<int>(std::lround(0.08 * sampleRate)));
  measure::OfflineRenderer::Options opts;
  opts.sampleRate = static_cast<double>(sampleRate);
  opts.blockSize = std::max(64, blockSize);

  try {
    const auto buf = measure::OfflineRenderer::render(manager, pluginId, midi,
                                                      totalSamples, opts);
    float peak = 0.0f;
    for (int c = 0; c < buf.getNumChannels(); ++c)
      peak = std::max(peak, buf.getMagnitude(c, 0, buf.getNumSamples()));
    return peak >= 1.0e-3f; // -60 dBFS
  } catch (...) {
    return false;
  }
}

void pumpSettleDelayMs(int durationMs) {
  if (durationMs <= 0)
    return;
  // Pump the message loop (instead of sleeping) so plugins that finish
  // loading / applying state on the message thread make progress.
  if (auto *mm = juce::MessageManager::getInstanceWithoutCreating();
      mm != nullptr && mm->isThisTheMessageThread())
    measure::OfflineRenderer::pumpMessageLoopIfOnMessageThread(durationMs);
  else
    std::this_thread::sleep_for(std::chrono::milliseconds(durationMs));
}

/** Wait for async-streaming samplers (e.g. Orchestral Tools SINE Player) to
 *  finish background sample preloading after setStateInformation().
 *  Zero-overhead for synchronous plugins whose representative articulations
 *  already respond on the very first check. */
void waitForSamplePreloadSettle(
    hosting::HostedPluginManager &manager, std::uint32_t pluginId,
    const std::string &pluginName,
    const std::vector<std::pair<juce::File, schemas::Articulation>> &loadedArts,
    const std::set<int> &excludedNotes, int sampleRate, int blockSize,
    std::ostream &out) {
  if (loadedArts.empty())
    return;

  // Pick up to 3 representative articulations (first, middle, last).
  std::vector<std::size_t> probeIdx;
  probeIdx.push_back(0);
  if (loadedArts.size() >= 3)
    probeIdx.push_back(loadedArts.size() / 2);
  if (loadedArts.size() >= 2)
    probeIdx.push_back(loadedArts.size() - 1);

  std::vector<bool> audible(probeIdx.size(), false);
  auto checkPending = [&]() -> int {
    int ready = 0;
    for (std::size_t i = 0; i < probeIdx.size(); ++i) {
      if (!audible[i])
        audible[i] = probeArticulationAudible(
            manager, pluginId, loadedArts[probeIdx[i]].second, excludedNotes,
            sampleRate, blockSize);
      if (audible[i])
        ++ready;
    }
    return ready;
  };

  const bool isKnownAsyncStreamer =
      juce::String(pluginName).containsIgnoreCase("SINE");

  const auto startTime = std::chrono::steady_clock::now();
  int readyCount = checkPending();

  if (readyCount == static_cast<int>(probeIdx.size()) &&
      !isKnownAsyncStreamer) {
    measure::OfflineRenderer::FlushOptions fopts;
    fopts.sampleRate = static_cast<double>(sampleRate);
    fopts.blockSize = std::max(64, blockSize);
    fopts.maxFlushMs = 500.0;
    try {
      (void)measure::OfflineRenderer::flushTail(manager, pluginId, fopts);
    } catch (...) {
    }
    return;
  }

  constexpr int kMaxSettleMs = 15000;
  constexpr int kPollStepMs = 500;
  constexpr int kGraceAfterMs = 1500;

  if (readyCount < static_cast<int>(probeIdx.size())) {
    out << "[run-one] Waiting for sample preload to settle (" << readyCount
        << "/" << probeIdx.size() << " probe articulation(s) ready)...\n";
    while (readyCount < static_cast<int>(probeIdx.size())) {
      const auto elapsedMs =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - startTime)
              .count();
      if (elapsedMs >= kMaxSettleMs)
        break;
      pumpSettleDelayMs(kPollStepMs);
      readyCount = checkPending();
    }
  }

  // Brief grace window so remaining articulations/RR layers finish preloading.
  pumpSettleDelayMs(kGraceAfterMs);

  const double totalSec = std::chrono::duration<double>(
                              std::chrono::steady_clock::now() - startTime)
                              .count();
  out << "[run-one] Sample preload settle done in " << std::fixed
      << std::setprecision(1) << totalSec << "s (" << readyCount << "/"
      << probeIdx.size() << " probe articulation(s) audible).\n";

  measure::OfflineRenderer::FlushOptions fopts;
  fopts.sampleRate = static_cast<double>(sampleRate);
  fopts.blockSize = std::max(64, blockSize);
  fopts.maxFlushMs = 1000.0;
  try {
    (void)measure::OfflineRenderer::flushTail(manager, pluginId, fopts);
  } catch (...) {
  }
}

namespace {

bool hasManualAnchorInFeatureFile(const juce::File &featFile) {
  if (!featFile.existsAsFile())
    return false;
  const auto text = featFile.loadFileAsString();
  return text.contains("manual_anchor_ms:") ||
         text.contains("manual_attack_anchor_ms:");
}

int recomputeCellFeaturesForRun(project::Project &proj,
                                const juce::File &runDir, bool force,
                                const std::set<std::string> &skipCellIds) {
  const auto manifestFile = runDir.getChildFile("manifest.yaml");
  if (!runDir.isDirectory() || !manifestFile.existsAsFile())
    return 0;

  const auto manifest =
      io::YamlIO::load(manifestFile).as<schemas::Manifest>();

  std::unordered_map<std::string, schemas::Articulation> artByKey;
  for (const auto &f : proj.articulationFiles()) {
    try {
      auto art = io::YamlIO::load(f).as<schemas::Articulation>();
      if (art.name.empty())
        art.name = f.getFileNameWithoutExtension().toStdString();
      artByKey[measure::sanitiseArticulationKey(art.name)] = std::move(art);
    } catch (...) {
    }
  }

  struct RecomputeJob {
    juce::File wavFile;
    juce::File featFile;
    schemas::ArticulationType type{schemas::ArticulationType::Legato};
    int note1{0};
    int note2{0};
    int holdFirstMs{1000};
    int soundingOffsetSemitones{0};
    float sustainLevelDbfs{-20.0f};
    bool recomputeShort{false};
    bool recomputeLegato{false};
    bool recomputeSustain{false};
    schemas::ShortOnsetConfig targetShortCfg;
    schemas::LegatoOnsetConfig targetLegatoCfg;
    schemas::SustainOnsetConfig targetSustainCfg;
  };

  std::vector<RecomputeJob> jobs;
  for (const auto &cell : manifest.cells) {
    if (cell.status != schemas::CellStatus::Done)
      continue;
    if (skipCellIds.count(cell.cellId) > 0)
      continue;
    const auto parsed = measure::parseCellId(cell.cellId);
    if (!parsed.has_value() || parsed->warmup)
      continue;
    const auto it = artByKey.find(parsed->articulationKey);
    if (it == artByKey.end())
      continue;

    const auto type = it->second.type;
    const bool isShort = (type == schemas::ArticulationType::Short);
    const bool isLegato = (type == schemas::ArticulationType::Legato);
    const bool isSustainLike =
        (type == schemas::ArticulationType::Sustain ||
         type == schemas::ArticulationType::Trill ||
         type == schemas::ArticulationType::FromPrefix);
    if (!isShort && !isLegato && !isSustainLike)
      continue;
    if (isLegato && !parsed->startNote.has_value())
      continue;

    const auto featFile = runDir.getChildFile(cell.featuresPath);
    const auto wavFile = runDir.getChildFile(cell.audioPath);
    if (!featFile.existsAsFile() || !wavFile.existsAsFile())
      continue;

    const auto read = analysis::readCellFeatures(featFile);
    if (!read.has_value() || analysis::isSilentCell(*read))
      continue;

    const schemas::ShortOnsetConfig targetShortCfg =
        it->second.shortOnset.value_or(schemas::ShortOnsetConfig{});
    const schemas::LegatoOnsetConfig targetLegatoCfg =
        it->second.legatoOnset.value_or(schemas::LegatoOnsetConfig{});
    const schemas::SustainOnsetConfig targetSustainCfg =
        it->second.sustainOnset.value_or(schemas::SustainOnsetConfig{});

    const bool missingShortEarlyPeak =
        (read->onsetByDetector.find("early_peak_threshold") ==
         read->onsetByDetector.end());
    const bool missingSustainEarlyPeak =
        (read->sustainOnsetByDetector.find("early_peak_threshold") ==
         read->sustainOnsetByDetector.end());
    const bool doShort =
        isShort && (force || missingShortEarlyPeak ||
                    read->shortOnsetConfigSnapshot != targetShortCfg);
    const bool doLegato =
        isLegato &&
        (force || read->legatoOnsetConfigSnapshot != targetLegatoCfg);
    const bool doSustain =
        (isLegato || isSustainLike) &&
        (force || missingSustainEarlyPeak ||
         read->sustainOnsetConfigSnapshot != targetSustainCfg);
    if (!doShort && !doLegato && !doSustain)
      continue;

    const int holdFirstMs =
        it->second.legato.has_value() ? it->second.legato->holdFirstMs : 1000;
    const float sustainLvl =
        read->sustainLevelDbfs.has_value()
            ? static_cast<float>(*read->sustainLevelDbfs)
            : -20.0f;
    jobs.push_back({wavFile,
                    featFile,
                    type,
                    parsed->startNote.value_or(parsed->note),
                    parsed->note,
                    holdFirstMs,
                    it->second.soundingOffsetSemitones,
                    sustainLvl,
                    doShort,
                    doLegato,
                    doSustain,
                    targetShortCfg,
                    targetLegatoCfg,
                    targetSustainCfg});
  }

  std::atomic<std::size_t> nextJob{0};
  std::atomic<int> updatedCount{0};

  if (!jobs.empty()) {
    const unsigned int numThreads =
        std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    auto worker = [&]() {
      juce::AudioFormatManager fm;
      fm.registerBasicFormats();
      while (true) {
        const std::size_t idx =
            nextJob.fetch_add(1, std::memory_order_relaxed);
        if (idx >= jobs.size())
          break;
        const auto &job = jobs[idx];
        try {
          auto node = io::YamlIO::load(job.featFile);
          const int pdcSamples =
              node["pdc_samples"] ? node["pdc_samples"].as<int>() : 0;

          std::unique_ptr<juce::AudioFormatReader> reader(
              fm.createReaderFor(job.wavFile));
          if (reader == nullptr || reader->sampleRate <= 0.0 ||
              reader->lengthInSamples <= 0)
            continue;

          analysis::CachedCellAudio cached;
          cached.sampleRate =
              static_cast<int>(std::lround(reader->sampleRate));
          cached.pdcSamples = pdcSamples;
          cached.audio.setSize(static_cast<int>(reader->numChannels),
                               static_cast<int>(reader->lengthInSamples));
          reader->read(&cached.audio, 0, cached.audio.getNumSamples(), 0, true,
                       true);

          auto metricsNode = node["metrics"];
          if (!metricsNode || !metricsNode.IsMap())
            continue;

          if (job.recomputeShort) {
            const auto ocfg = analysis::toOnsetCfg(job.targetShortCfg);
            const auto eptMs = analysis::recomputeShortOnsetMs(
                cached, measure::OnsetDetectorKind::EarlyPeakThreshold, ocfg);

            auto onsetNode = metricsNode["onset_ms"];
            if (!onsetNode || !onsetNode.IsMap())
              onsetNode = YAML::Node(YAML::NodeType::Map);

            if (eptMs.has_value())
              onsetNode["early_peak_threshold"] = *eptMs;
            else
              onsetNode.remove("early_peak_threshold");

            metricsNode["onset_ms"] = onsetNode;
            metricsNode["short_onset_config"] = job.targetShortCfg;
          }

          if (job.recomputeLegato) {
            auto lcfg = analysis::toLegatoCfg(job.targetLegatoCfg);
            lcfg.soundingOffsetSemitones = job.soundingOffsetSemitones;
            const auto tsfMs = analysis::recomputeLegatoOnsetMs(
                cached, measure::LegatoOnsetDetectorKind::TargetedSpectralFlux,
                lcfg, job.note1, job.note2, job.holdFirstMs);
            const auto hebMs = analysis::recomputeLegatoOnsetMs(
                cached, measure::LegatoOnsetDetectorKind::HarmonicEnergyBalance,
                lcfg, job.note1, job.note2, job.holdFirstMs);

            auto legatoNode = metricsNode["legato_onset_ms"];
            if (!legatoNode || !legatoNode.IsMap())
              legatoNode = YAML::Node(YAML::NodeType::Map);

            if (tsfMs.has_value())
              legatoNode["targeted_spectral_flux"] = *tsfMs;
            else
              legatoNode.remove("targeted_spectral_flux");

            if (hebMs.has_value())
              legatoNode["harmonic_energy_balance"] = *hebMs;
            else
              legatoNode.remove("harmonic_energy_balance");

            metricsNode["legato_onset_ms"] = legatoNode;
            metricsNode["legato_onset_config"] = job.targetLegatoCfg;
          }

          if (job.recomputeSustain) {
            const auto scfg = analysis::toSustainCfg(job.targetSustainCfg);
            const auto eptMs =
                (job.type == schemas::ArticulationType::Legato)
                    ? analysis::recomputeLegatoAttackOnsetMs(
                          cached,
                          measure::SustainOnsetDetectorKind::EarlyPeakThreshold,
                          scfg, job.note1, job.holdFirstMs)
                    : analysis::recomputeSustainOnsetMs(
                          cached,
                          measure::SustainOnsetDetectorKind::EarlyPeakThreshold,
                          scfg, job.note2, job.sustainLevelDbfs);

            auto sustainNode = metricsNode["sustain_onset_ms"];
            if (!sustainNode || !sustainNode.IsMap())
              sustainNode = YAML::Node(YAML::NodeType::Map);

            if (eptMs.has_value())
              sustainNode["early_peak_threshold"] = *eptMs;
            else
              sustainNode.remove("early_peak_threshold");

            metricsNode["sustain_onset_ms"] = sustainNode;
            metricsNode["sustain_onset_config"] = job.targetSustainCfg;
          }

          node["metrics"] = metricsNode;
          io::YamlIO::saveAtomic(job.featFile, node);
          updatedCount.fetch_add(1, std::memory_order_relaxed);
        } catch (...) {
          // Non-fatal: keep existing feature file on error.
        }
      }
    };

    const unsigned int nWorkers =
        std::min(numThreads, static_cast<unsigned int>(jobs.size()));
    std::vector<std::thread> pool;
    pool.reserve(nWorkers);
    for (unsigned int t = 0; t < nWorkers; ++t)
      pool.emplace_back(worker);
    for (auto &th : pool)
      th.join();
  }

  return updatedCount.load(std::memory_order_relaxed);
}

} // namespace

SyncPruneStats pruneObsoleteCellsInRunDir(
    const juce::File &runDir, const std::vector<measure::Cell> &plannedCells,
    bool dryRun) {
  SyncPruneStats stats;
  const auto manifestFile = runDir.getChildFile("manifest.yaml");
  const auto audioDir = runDir.getChildFile("audio");
  const auto featuresDir = runDir.getChildFile("features");

  std::set<std::string> wantedIds;
  for (const auto &c : plannedCells)
    wantedIds.insert(measure::cellId(c));

  schemas::Manifest manifest;
  bool hasManifest = false;
  if (manifestFile.existsAsFile()) {
    manifest = io::YamlIO::load(manifestFile).as<schemas::Manifest>();
    hasManifest = true;
  }

  std::set<std::string> seenManifestIds;
  std::vector<schemas::ManifestCell> keptManifestCells;
  keptManifestCells.reserve(manifest.cells.size());

  for (const auto &mc : manifest.cells) {
    seenManifestIds.insert(mc.cellId);
    const auto wavFile =
        mc.audioPath.empty()
            ? audioDir.getChildFile(juce::String(mc.cellId) + ".wav")
            : runDir.getChildFile(mc.audioPath);
    const auto featFile =
        mc.featuresPath.empty()
            ? featuresDir.getChildFile(juce::String(mc.cellId) + ".yaml")
            : runDir.getChildFile(mc.featuresPath);

    if (wantedIds.count(mc.cellId) == 0) {
      ++stats.prunedManifestCells;
      if (hasManualAnchorInFeatureFile(featFile))
        ++stats.prunedManualAnchors;
      if (!dryRun) {
        if (wavFile.existsAsFile())
          wavFile.deleteFile();
        if (featFile.existsAsFile())
          featFile.deleteFile();
      }
      continue;
    }

    if (mc.status == schemas::CellStatus::Done) {
      const auto parsedMc = measure::parseCellId(mc.cellId);
      const bool isWarmupCell = parsedMc.has_value() && parsedMc->warmup;
      if (!isWarmupCell && !wavFile.existsAsFile()) {
        ++stats.missingAudioDropped;
        if (!dryRun && featFile.existsAsFile())
          featFile.deleteFile();
        continue;
      }
      keptManifestCells.push_back(mc);
      stats.keptCellIds.insert(mc.cellId);
    } else if (mc.status == schemas::CellStatus::Pruned) {
      keptManifestCells.push_back(mc);
      stats.keptCellIds.insert(mc.cellId);
    }
    // Failed / Pending cells are dropped so Pipeline retries them cleanly.
  }

  // Sweep orphan audio / feature files not in wantedIds (and not already
  // accounted for in manifest.cells).
  if (audioDir.isDirectory()) {
    for (const auto &f :
         audioDir.findChildFiles(juce::File::findFiles, false, "*.wav")) {
      const auto stem = f.getFileNameWithoutExtension().toStdString();
      if (wantedIds.count(stem) == 0 && seenManifestIds.count(stem) == 0) {
        ++stats.prunedOrphanFiles;
        if (!dryRun)
          f.deleteFile();
      }
    }
  }
  if (featuresDir.isDirectory()) {
    for (const auto &f :
         featuresDir.findChildFiles(juce::File::findFiles, false, "*.yaml")) {
      const auto stem = f.getFileNameWithoutExtension().toStdString();
      if (wantedIds.count(stem) == 0 && seenManifestIds.count(stem) == 0) {
        ++stats.prunedOrphanFiles;
        if (hasManualAnchorInFeatureFile(f))
          ++stats.prunedManualAnchors;
        if (!dryRun)
          f.deleteFile();
      }
    }
  }

  // Count missing non-warmup cells and identify articulations that will record
  // new cells so we can re-arm their warmup cell(s).
  std::set<std::string> artsWithMissing;
  for (const auto &c : plannedCells) {
    if (c.isWarmup)
      continue;
    if (stats.keptCellIds.count(measure::cellId(c)) == 0) {
      ++stats.missingCells;
      artsWithMissing.insert(measure::sanitiseArticulationKey(c.articulationName));
    }
  }

  if (!artsWithMissing.empty()) {
    std::vector<schemas::ManifestCell> finalKept;
    finalKept.reserve(keptManifestCells.size());
    for (auto &mc : keptManifestCells) {
      const auto parsed = measure::parseCellId(mc.cellId);
      if (parsed.has_value() && parsed->warmup &&
          artsWithMissing.count(parsed->articulationKey) > 0) {
        ++stats.rearmedWarmups;
        stats.keptCellIds.erase(mc.cellId);
        continue;
      }
      finalKept.push_back(std::move(mc));
    }
    keptManifestCells = std::move(finalKept);
  }

  stats.keptCells = static_cast<int>(stats.keptCellIds.size());

  if (!dryRun && hasManifest) {
    manifest.cells = std::move(keptManifestCells);
    io::YamlIO::saveAtomic(
        manifestFile, YAML::convert<schemas::Manifest>::encode(manifest));
  }

  return stats;
}

int runValidate(const juce::File &planFile, std::ostream &out,
                std::ostream &err) {
  schemas::BatchPlan plan;
  try {
    plan = schemas::loadBatchPlan(planFile);
  } catch (const std::exception &e) {
    err << "Validation failed: " << e.what() << "\n";
    return 1;
  }

  const auto val = schemas::validateBatchPlan(plan);

  std::map<schemas::BatchItemStatus, int> byStatus;
  std::map<int, int> byPriority;
  for (const auto &inst : plan.instruments) {
    ++byStatus[inst.status];
    ++byPriority[inst.priority];
  }

  out << "Batch Plan: "
      << (plan.name.empty() ? planFile.getFileName().toStdString() : plan.name)
      << " (schema v" << plan.schemaVersion << ", " << plan.instruments.size()
      << " instrument(s))\n";

  out << "By status:\n";
  for (const auto st :
       {schemas::BatchItemStatus::Pending, schemas::BatchItemStatus::NeedsPrep,
        schemas::BatchItemStatus::Running, schemas::BatchItemStatus::Done,
        schemas::BatchItemStatus::Failed, schemas::BatchItemStatus::Skipped}) {
    if (const auto count = byStatus[st]; count > 0)
      out << "  " << std::setw(12) << std::left << schemas::toString(st)
          << count << "\n";
  }

  out << "By priority:\n";
  for (const auto &[prio, count] : byPriority)
    out << "  P" << prio << ": " << count << "\n";

  for (const auto &w : val.warnings)
    out << "Warning: " << w << "\n";

  if (!val.ok) {
    for (const auto &e : val.errors)
      err << "Error: " << e << "\n";
    return 1;
  }

  out << "Status: VALID\n";
  return 0;
}

int runOne(const CliArgs &args, std::ostream &out, std::ostream &err) {
  const auto startClock = std::chrono::steady_clock::now();
  auto elapsedSec = [&]() -> double {
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(now - startClock).count();
  };

  const juce::File projectDir = resolveRelativePath(
      args.projectDir, juce::File::getCurrentWorkingDirectory());

  std::optional<schemas::BatchPlan> plan;
  const schemas::BatchInstrument *batchInst = nullptr;
  juce::File planDir = juce::File::getCurrentWorkingDirectory();

  if (!args.planPath.empty()) {
    const auto planFile = resolveRelativePath(
        args.planPath, juce::File::getCurrentWorkingDirectory());
    planDir = planFile.getParentDirectory();
    try {
      plan = schemas::loadBatchPlan(planFile);
    } catch (const std::exception &e) {
      err << "[run-one] Failed to load batch plan: " << e.what() << "\n";
      return 1;
    }

    for (const auto &inst : plan->instruments) {
      if (inst.id == args.instrumentId) {
        batchInst = &inst;
        break;
      }
    }
    if (batchInst == nullptr) {
      err << "[run-one] Instrument id '" << args.instrumentId
          << "' not found in plan.\n";
      return 1;
    }
  }

  // Check loader support before doing any heavy work.
  if (batchInst != nullptr) {
    switch (batchInst->loader) {
    case schemas::BatchLoaderType::NeedsManualPrep:
      out << "[run-one] Skipping '" << batchInst->id
          << "': loader is needs_manual_prep (manual patch capture "
             "required).\n";
      return 0;
    case schemas::BatchLoaderType::VstPreset:
    case schemas::BatchLoaderType::KontaktNkiDnd:
    case schemas::BatchLoaderType::OpusOib:
    case schemas::BatchLoaderType::SavedPatch:
      break;
    }
  }

  schemas::SamplingProfileConfig activeProfile =
      *schemas::getBuiltInSamplingProfile("full");
  if (batchInst != nullptr && plan.has_value()) {
    if (const auto resolved =
            schemas::resolveSamplingProfile(*plan, batchInst->samplingProfile))
      activeProfile = *resolved;
  }

  // Dry-run mode (non-sync): validate setup and exit cleanly without loading any plugin.
  // Sync dry-run runs further down after diffing the existing run directory.
  if (args.dryRun && !args.sync) {
    out << "[run-one] DRY RUN for "
        << (batchInst != nullptr ? batchInst->id
                                 : projectDir.getFileName().toStdString())
        << " at " << projectDir.getFullPathName().toStdString() << "\n";
    if (batchInst != nullptr) {
      out << "  library:    " << batchInst->library << "\n"
          << "  instrument: " << batchInst->instrument << "\n"
          << "  loader:     " << schemas::toString(batchInst->loader) << "\n"
          << "  profile:    "
          << (batchInst->samplingProfile.empty() ? "full"
                                                 : batchInst->samplingProfile)
          << "\n";
    }
    return 0;
  }

  // Load or initialize project.
  std::optional<project::Project> proj;
  try {
    if (projectDir.getChildFile("project.yaml").existsAsFile()) {
      proj = project::ProjectIO::load(projectDir);
      proj->refresh();
    } else if (batchInst != nullptr) {
      const std::string projName = !batchInst->instrument.empty()
                                       ? batchInst->instrument
                                       : batchInst->id;
      proj = project::ProjectScaffold::create(projectDir, projName);
    } else {
      const std::string msg = "project.yaml not found in " +
                              projectDir.getFullPathName().toStdString();
      err << "[run-one] Error: " << msg << "\n";
      return 1;
    }
  } catch (const std::exception &e) {
    const std::string msg =
        std::string("Failed to load/create project: ") + e.what();
    err << "[run-one] Error: " << msg << "\n";
    writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
    return 1;
  }

  // If batchInst provides pluginPath / patchPath and the project doesn't yet
  // have them, wire them in.
  if (batchInst != nullptr) {
    if (!proj->hasPlugin() && !batchInst->pluginPath.empty()) {
      schemas::Plugin p;
      p.name =
          batchInst->pluginName.empty() ? batchInst->id : batchInst->pluginName;
      p.path = batchInst->pluginPath;
      io::YamlIO::saveAtomic(proj->root().getChildFile("plugin.yaml"),
                             YAML::Node(p));
      proj->data().pluginYaml = "plugin.yaml";
      project::ProjectIO::save(*proj);
    }
    if (batchInst->loader == schemas::BatchLoaderType::SavedPatch &&
        !proj->hasPatch() && !batchInst->patchPath.empty()) {
      const auto patchFile = resolveRelativePath(batchInst->patchPath, planDir);
      if (patchFile.existsAsFile()) {
        const auto rel =
            patchFile.getRelativePathFrom(proj->root()).toStdString();
        proj->data().patchYaml = rel;
        project::ProjectIO::save(*proj);
      }
    }
  }

  // Import expression map if configured and project has no articulations yet.
  std::set<int> keyswitchNotes;
  if (batchInst != nullptr) {
    try {
      importExpressionMapIfNeeded(*proj, *batchInst, activeProfile, planDir,
                                  keyswitchNotes, out);
    } catch (const std::exception &e) {
      const std::string msg = e.what();
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }
  }

  if (!proj->hasArticulations()) {
    const std::string msg = "Project has no articulations to measure.";
    err << "[run-one] Error: " << msg << "\n";
    writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
    return 1;
  }

  // Sync mode: inspect existing latest run, determine which probes and cells
  // are actually needed, handle --dry-run, and skip loading the plugin
  // altogether when only pruning + feature recomputation are needed.
  juce::File syncRunDir;
  // Host settings of the run being synced, so newly recorded cells match the
  // run's existing cells (e.g. a GUI run at 44.1 kHz / 512).
  int syncSampleRate = 0;
  int syncBlockSize = 0;
  std::unordered_map<std::string, measure::VelocityZoneProfile> existingVelByKey;
  std::unordered_map<std::string, measure::Cc1ZoneProfile> existingCc1ByKey;
  struct SyncArtNeed {
    bool range{false};
    bool rr{false};
    bool dynamics{false};
    bool velZones{false};
    bool cc1Zones{false};
    bool legatoHold{false};
  };
  std::unordered_map<std::string, SyncArtNeed> syncNeedByKey;

  const bool planDoRangeProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeRange);
  const bool planDoRrProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeRoundRobins);
  const bool planDoDynamicsProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeDynamics);
  const bool planDoVelZoneProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeVelocityZones);

  auto syncArticulationToCurrentDefaults =
      [&](schemas::Articulation &art) -> bool {
    bool changed = false;
    if (art.type == schemas::ArticulationType::Legato &&
        art.legato.has_value()) {
      const schemas::LegatoConfig defLeg;
      const auto &wantIntervals = !activeProfile.legatoIntervals.empty()
                                      ? activeProfile.legatoIntervals
                                      : defLeg.intervals;
      const auto &wantDirections = !activeProfile.legatoDirections.empty()
                                       ? activeProfile.legatoDirections
                                       : defLeg.directions;
      if (art.legato->intervals != wantIntervals) {
        art.legato->intervals = wantIntervals;
        changed = true;
      }
      if (art.legato->directions != wantDirections) {
        art.legato->directions = wantDirections;
        changed = true;
      }
    }
    return changed;
  };

  if (args.sync) {
    syncRunDir = proj->lastRunDir();
    if (!syncRunDir.isDirectory() ||
        !syncRunDir.getChildFile("manifest.yaml").existsAsFile()) {
      out << "[sync] No existing run for '"
          << (batchInst != nullptr ? batchInst->id
                                   : projectDir.getFileName().toStdString())
          << "' — skipping.\n";
      return 0;
    }

    try {
      const auto runManifest =
          io::YamlIO::load(syncRunDir.getChildFile("manifest.yaml"))
              .as<schemas::Manifest>();
      if (runManifest.sampleRate > 0 && runManifest.blockSize > 0) {
        syncSampleRate = runManifest.sampleRate;
        syncBlockSize = runManifest.blockSize;
      }
    } catch (...) {
      // Unreadable manifest: fall back to the CLI defaults.
    }

    const auto velZonesFile = syncRunDir.getChildFile("velocity_zones.yaml");
    const auto cc1ZonesFile = syncRunDir.getChildFile("cc1_zones.yaml");
    const bool hasVelZonesFile = velZonesFile.existsAsFile();
    const bool hasCc1ZonesFile = cc1ZonesFile.existsAsFile();

    for (auto &prof : measure::loadVelocityZonesFile(velZonesFile))
      existingVelByKey[prof.articulationKey] = std::move(prof);
    for (auto &prof : measure::loadCc1ZonesFile(cc1ZonesFile))
      existingCc1ByKey[prof.articulationKey] = std::move(prof);

    std::vector<std::pair<juce::File, schemas::Articulation>> preArts;
    std::vector<schemas::Articulation> preArtList;
    int probesNeededCount = 0;

    for (const auto &artFile : proj->articulationFiles()) {
      auto art = io::YamlIO::load(artFile).as<schemas::Articulation>();
      if (art.name.empty())
        art.name = artFile.getFileNameWithoutExtension().toStdString();
      if (batchInst != nullptr && !schemas::matchesArticulationFilters(
                                      art.name, batchInst->articulationInclude,
                                      batchInst->articulationExclude)) {
        continue;
      }
      syncArticulationToCurrentDefaults(art);

      const auto key = measure::sanitiseArticulationKey(art.name);
      SyncArtNeed need;
      const bool hasValidRange =
          art.range.low >= 0 && art.range.high > art.range.low;
      need.range = planDoRangeProbe && (args.reprobe || !hasValidRange);
      need.rr = planDoRrProbe &&
                (args.reprobe || !art.roundRobin.has_value() ||
                 (art.type == schemas::ArticulationType::Legato &&
                  !art.roundRobinTransition.has_value()));
      need.dynamics = planDoDynamicsProbe && args.reprobe;

      if (planDoVelZoneProbe) {
        const auto vit = existingVelByKey.find(key);
        const bool isLegato = (art.type == schemas::ArticulationType::Legato);
        // Non-legato adaptive velocity/CC1 probes only write a profile when
        // >= 2 zones or a ramp are detected; if velocity_zones.yaml /
        // cc1_zones.yaml already exists in the run, unlisted non-legato
        // articulations were already probed and found flat.  Legato always
        // writes a profile, so missing profile or missing attack_points/zones
        // indicates a pre-update run.
        const bool missingLegatoProfile =
            isLegato && (vit == existingVelByKey.end() ||
                         (vit->second.attackPoints.empty() &&
                          vit->second.attackZones.empty()));
        const auto &effVels = art.velocitiesOverride.has_value()
                                  ? *art.velocitiesOverride
                                  : proj->data().measurementDefaults.velocities;
        const bool canVel = isLegato || effVels.size() > 1;
        need.velZones =
            canVel && (args.reprobe || !hasVelZonesFile || missingLegatoProfile);

        const auto &effCc1 = art.cc1Override.has_value()
                                 ? *art.cc1Override
                                 : proj->data().measurementDefaults.cc1Values;
        const bool isCc1Driven =
            (isLegato || art.type == schemas::ArticulationType::Sustain);
        const bool canCc1 =
            !effCc1.empty() && (effCc1.size() > 1 || isCc1Driven) &&
            std::none_of(effCc1.begin(), effCc1.end(),
                         [](int v) { return v < 0; });
        const auto cit = existingCc1ByKey.find(key);
        const bool missingLegatoCc1Attack =
            isLegato && cit != existingCc1ByKey.end() &&
            cit->second.attackPoints.empty() && cit->second.attackZones.empty();
        need.cc1Zones =
            canCc1 &&
            (args.reprobe || !hasCc1ZonesFile || missingLegatoCc1Attack);
      }

      need.legatoHold = !args.noProbe && args.reprobe &&
                        art.type == schemas::ArticulationType::Legato &&
                        art.legato.has_value();

      if (need.range || need.rr || need.dynamics || need.velZones ||
          need.cc1Zones || need.legatoHold) {
        ++probesNeededCount;
      }
      syncNeedByKey[key] = need;
      preArtList.push_back(art);
      preArts.emplace_back(artFile, std::move(art));
    }

    const auto prePlanned =
        measure::expandArticulations(preArtList, proj->data().measurementDefaults);
    const auto preStats =
        pruneObsoleteCellsInRunDir(syncRunDir, prePlanned, /*dryRun=*/true);

    const std::string label =
        batchInst != nullptr ? batchInst->id
                             : projectDir.getFileName().toStdString();
    out << "[sync] '" << label << "' ("
        << syncRunDir.getFileName().toStdString() << "): kept="
        << preStats.keptCells << ", prune=" << preStats.prunedManifestCells
        << " (+" << preStats.prunedOrphanFiles << " orphans), missing="
        << preStats.missingCells << ", probes_needed=" << probesNeededCount
        << (preStats.prunedManualAnchors > 0
                ? (", WARNING: " + std::to_string(preStats.prunedManualAnchors) +
                   " pruned manual anchor(s)")
                : std::string())
        << "\n";
    out.flush();

    if (args.dryRun)
      return 0;

    if (probesNeededCount == 0 && preStats.missingCells == 0) {
      for (const auto &[artFile, art] : preArts)
        io::YamlIO::saveAtomic(artFile, YAML::Node(art));

      const auto pruneStats =
          pruneObsoleteCellsInRunDir(syncRunDir, prePlanned, /*dryRun=*/false);
      out << "[sync] No probes or missing cells needed — skipped loading plugin"
          << " (pruned " << pruneStats.prunedManifestCells << " cell(s), "
          << pruneStats.prunedOrphanFiles << " orphan(s)).\n";

      const int updated = recomputeCellFeaturesForRun(
          *proj, syncRunDir, /*force=*/true, {});
      out << "[sync] Recomputed features for " << updated << " kept cell(s).\n";

      std::string pluginNameForSummary =
          batchInst != nullptr ? batchInst->pluginName : std::string();
      const auto latestSummaryFile =
          proj->root().getChildFile("latest_summary.yaml");
      if (pluginNameForSummary.empty() && latestSummaryFile.existsAsFile()) {
        try {
          pluginNameForSummary =
              schemas::loadInstrumentSummary(latestSummaryFile).pluginName;
        } catch (...) {
        }
      }

      const auto reportFile = syncRunDir.getChildFile("report.html");
      const auto htmlRes = analysis::writeHtmlReport(*proj, syncRunDir, reportFile);
      if (!htmlRes.ok)
        out << "[sync] Warning: HTML report generation failed: "
            << htmlRes.errorMessage.toStdString() << "\n";

      const auto summary = analyzeAndSummarizeRun(
          *proj, syncRunDir, batchInst, elapsedSec(), reportFile,
          pluginNameForSummary);
      schemas::saveInstrumentSummary(syncRunDir.getChildFile("summary.yaml"),
                                     summary);
      schemas::saveInstrumentSummary(latestSummaryFile, summary);
      if (htmlRes.ok)
        proj->data().lastReport =
            reportFile.getRelativePathFrom(proj->root()).toStdString();
      project::ProjectIO::save(*proj);

      out << "[sync] Done in " << std::fixed << std::setprecision(1)
          << elapsedSec() << "s (" << summary.articulations.size()
          << " articulation(s) summarized).\n";
      return 0;
    }
  }

  // Load plugin & patch (or VST3 preset).
  hosting::HostedPluginManager manager;
  if (args.sync && syncSampleRate > 0 && syncBlockSize > 0) {
    // Prepare before loading so the plugin is created at the run's rate.
    manager.prepareToPlay(static_cast<double>(syncSampleRate), syncBlockSize);
    out << "[sync] Using run host settings " << syncSampleRate << " Hz / "
        << syncBlockSize << " samples (from manifest.yaml).\n";
  }
  project::PluginLoader::RestoreResult restore;

  if (batchInst != nullptr &&
      batchInst->loader == schemas::BatchLoaderType::VstPreset) {
    if (batchInst->patchPath.empty()) {
      const std::string msg = "Loader 'vstpreset' requires patch_path pointing "
                              "to a .vstpreset file.";
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    const auto presetFile = resolveRelativePath(batchInst->patchPath, planDir);
    hosting::VstPresetData presetData;
    std::string presetErr;
    if (!hosting::loadVstPresetFile(presetFile, presetData, presetErr)) {
      const std::string msg = "Failed to load .vstpreset: " + presetErr;
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    out << "[run-one] Loading plugin for VST3 preset '"
        << presetFile.getFileName().toStdString() << "'...\n";

    if (proj->hasPlugin()) {
      restore = project::PluginLoader::restorePluginAndPatch(
          *proj, manager, /*allowBatchPlanFallback*/ false);
    } else if (!batchInst->pluginPath.empty()) {
      juce::PluginDescription desc;
      desc.name =
          juce::String(batchInst->pluginName.empty() ? batchInst->id
                                                     : batchInst->pluginName);
      desc.pluginFormatName = juce::String(batchInst->pluginFormat.empty()
                                               ? std::string("VST3")
                                               : batchInst->pluginFormat);
      desc.fileOrIdentifier = juce::String(batchInst->pluginPath);
      restore.description = desc;
      restore.pluginId = manager.loadPlugin(desc);
      restore.pluginLoaded = (restore.pluginId != 0);
      if (!restore.pluginLoaded)
        restore.errorMessage =
            "manager.loadPlugin returned 0 for " + desc.fileOrIdentifier;
    } else {
      restore.errorMessage = "Loader 'vstpreset' requires plugin_path or an "
                             "existing project plugin.yaml.";
    }

    if (!restore.pluginLoaded || restore.pluginId == 0) {
      const std::string msg =
          "Plugin load failed: " + restore.errorMessage.toStdString();
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    auto *instance = manager.getPluginInstance(restore.pluginId);
    std::string applyErr;
    if (instance == nullptr ||
        !hosting::applyVstPresetToPlugin(*instance, presetData, applyErr)) {
      manager.unloadPlugin(restore.pluginId);
      const std::string msg =
          "Failed to apply .vstpreset state: " +
          (applyErr.empty() ? std::string("plugin instance unavailable")
                            : applyErr);
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    restore.patchApplied = true;
    out << "[run-one] Loaded plugin '" << restore.description.name.toStdString()
        << "' and applied VST3 preset '"
        << presetFile.getFileName().toStdString()
        << "' (Comp: " << presetData.componentState.size()
        << " B, Cont: " << presetData.controllerState.size() << " B).\n";
  } else if (batchInst != nullptr &&
             batchInst->loader == schemas::BatchLoaderType::KontaktNkiDnd) {
    if (batchInst->patchPath.empty()) {
      const std::string msg = "Loader 'kontakt_nki_dnd' requires patch_path "
                              "pointing to a .nki/.nkm/.nksn/.nksf file.";
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    const auto patchFile = resolveRelativePath(batchInst->patchPath, planDir);
    if (!patchFile.existsAsFile()) {
      const std::string msg = "Kontakt patch file does not exist: " +
                              patchFile.getFullPathName().toStdString();
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    const auto ext = patchFile.getFileExtension().toLowerCase();
    const bool isNks = (ext == ".nksn" || ext == ".nksf");

    hosting::NksPresetData nksData;
    if (isNks) {
      std::string nksErr;
      if (!hosting::loadNksPresetFile(patchFile, nksData, nksErr)) {
        const std::string msg = "Failed to load NKS preset: " + nksErr;
        err << "[run-one] Error: " << msg << "\n";
        writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
        return 1;
      }
    }

    out << "[run-one] Loading plugin for Kontakt "
        << (isNks ? "NKS preset '" : "patch '")
        << patchFile.getFileName().toStdString() << "'...\n";

    if (proj->hasPlugin()) {
      restore = project::PluginLoader::restorePluginAndPatch(
          *proj, manager, /*allowBatchPlanFallback*/ false);
    } else if (!batchInst->pluginPath.empty()) {
      juce::PluginDescription desc;
      desc.name =
          juce::String(batchInst->pluginName.empty() ? batchInst->id
                                                     : batchInst->pluginName);
      desc.pluginFormatName = juce::String(batchInst->pluginFormat.empty()
                                               ? std::string("VST3")
                                               : batchInst->pluginFormat);
      desc.fileOrIdentifier = juce::String(batchInst->pluginPath);
      restore.description = desc;
      restore.pluginId = manager.loadPlugin(desc);
      restore.pluginLoaded = (restore.pluginId != 0);
      if (!restore.pluginLoaded)
        restore.errorMessage =
            "manager.loadPlugin returned 0 for " + desc.fileOrIdentifier;
    } else {
      restore.errorMessage = "Loader 'kontakt_nki_dnd' requires plugin_path or "
                             "an existing project plugin.yaml.";
    }

    if (!restore.pluginLoaded || restore.pluginId == 0) {
      const std::string msg =
          "Plugin load failed: " + restore.errorMessage.toStdString();
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    auto *instance = manager.getPluginInstance(restore.pluginId);
    if (instance == nullptr) {
      manager.unloadPlugin(restore.pluginId);
      const std::string msg =
          "Failed to load Kontakt patch: plugin instance unavailable.";
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    if (isNks) {
      std::string applyErr;
      if (!hosting::applyNksPresetToPlugin(*instance, nksData, applyErr)) {
        manager.unloadPlugin(restore.pluginId);
        const std::string msg = "Failed to apply NKS preset state: " + applyErr;
        err << "[run-one] Error: " << msg << "\n";
        writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
        return 1;
      }
      out << "[run-one] Loaded plugin '"
          << restore.description.name.toStdString()
          << "' and applied NKS preset '"
          << patchFile.getFileName().toStdString() << "' (PCHK v"
          << nksData.pchkVersion << ", " << nksData.pluginState.size()
          << " B).\n";
    } else {
      std::string nkiErr;
      constexpr int kDefaultSettleTimeoutMs = 30000;
      const juce::File snapshotFile =
          batchInst->snapshotPath.empty()
              ? juce::File{}
              : resolveRelativePath(batchInst->snapshotPath, planDir);
      if (!hosting::loadKontaktNkiIntoPlugin(*instance, patchFile,
                                             kDefaultSettleTimeoutMs, nkiErr,
                                             15000, snapshotFile,
                                             /*pumpAudioBlocks=*/true)) {
        manager.unloadPlugin(restore.pluginId);
        const std::string msg =
            "Failed to load Kontakt NKI via drag-and-drop: " + nkiErr;
        err << "[run-one] Error: " << msg << "\n";
        writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
        return 1;
      }
      out << "[run-one] Loaded plugin '"
          << restore.description.name.toStdString()
          << "' and dropped Kontakt patch '"
          << patchFile.getFileName().toStdString() << "'";
      if (snapshotFile != juce::File{})
        out << " + snapshot '" << snapshotFile.getFileName().toStdString()
            << "'";
      out << ".\n";
    }

    restore.patchApplied = true;
  } else if (batchInst != nullptr &&
             batchInst->loader == schemas::BatchLoaderType::OpusOib) {
    if (batchInst->patchPath.empty()) {
      const std::string msg = "Loader 'opus_oib' requires patch_path pointing "
                              "to an Opus .oib file.";
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    const auto oibFile = resolveRelativePath(batchInst->patchPath, planDir);
    hosting::VstPresetData presetData;
    hosting::OpusOibOptions oibOpts;
    oibOpts.disableReverb = batchInst->disableReverb;
    hosting::OpusOibInfo oibInfo;
    std::string oibErr;
    if (!hosting::loadOpusOibFile(oibFile, presetData, oibErr, oibOpts,
                                  &oibInfo)) {
      const std::string msg = "Failed to load Opus .oib: " + oibErr;
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    out << "[run-one] Loading plugin for Opus .oib '"
        << oibFile.getFileName().toStdString() << "'...\n";

    if (proj->hasPlugin()) {
      restore = project::PluginLoader::restorePluginAndPatch(
          *proj, manager, /*allowBatchPlanFallback*/ false);
    } else if (!batchInst->pluginPath.empty()) {
      juce::PluginDescription desc;
      desc.name =
          juce::String(batchInst->pluginName.empty() ? std::string("Opus")
                                                     : batchInst->pluginName);
      desc.pluginFormatName = juce::String(batchInst->pluginFormat.empty()
                                               ? std::string("VST3")
                                               : batchInst->pluginFormat);
      desc.fileOrIdentifier = juce::String(batchInst->pluginPath);
      restore.description = desc;
      restore.pluginId = manager.loadPlugin(desc);
      restore.pluginLoaded = (restore.pluginId != 0);
      if (!restore.pluginLoaded)
        restore.errorMessage =
            "manager.loadPlugin returned 0 for " + desc.fileOrIdentifier;
    } else {
      restore.errorMessage = "Loader 'opus_oib' requires plugin_path or an "
                             "existing project plugin.yaml.";
    }

    if (!restore.pluginLoaded || restore.pluginId == 0) {
      const std::string msg =
          "Plugin load failed: " + restore.errorMessage.toStdString();
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    auto *instance = manager.getPluginInstance(restore.pluginId);
    std::string applyErr;
    if (instance == nullptr ||
        !hosting::applyVstPresetToPlugin(*instance, presetData, applyErr)) {
      manager.unloadPlugin(restore.pluginId);
      const std::string msg =
          "Failed to apply Opus .oib state: " +
          (applyErr.empty() ? std::string("plugin instance unavailable")
                            : applyErr);
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    restore.patchApplied = true;
    out << "[run-one] Loaded plugin '" << restore.description.name.toStdString()
        << "' and applied Opus .oib '" << oibFile.getFileName().toStdString()
        << "'";
    if (oibOpts.disableReverb && oibInfo.reverbNodesDisabled > 0)
      out << " (disabled " << oibInfo.reverbNodesDisabled << " reverb node(s))";
    out << ".\n";
  } else {
    out << "[run-one] Loading plugin and patch...\n";
    restore = project::PluginLoader::restorePluginAndPatch(*proj, manager);
    if (!restore.pluginLoaded || restore.pluginId == 0) {
      const std::string msg =
          "Plugin load failed: " + restore.errorMessage.toStdString();
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    out << "[run-one] Loaded plugin '" << restore.description.name.toStdString()
        << "' (patch applied: " << (restore.patchApplied ? "yes" : "no")
        << ").\n";
  }

  const std::string pluginName = restore.description.name.toStdString();

  // Let the plugin finish applying its state on the message thread (the CLI
  // never runs a JUCE dispatch loop on its own).  Without this, EastWest Opus
  // ignores script parameters such as TRUE LEGATO and renders legato patches
  // polyphonically.
  measure::OfflineRenderer::pumpMessageLoopIfOnMessageThread(
      kPluginStateSettleMs);

  // Persist a patch.yaml + binary state snapshot if the patch was loaded via
  // vstpreset / kontakt_nki_dnd / opus_oib so opening this project in the
  // Standalone GUI restores the exact loaded instrument immediately.
  if (restore.patchApplied && !proj->hasPatch()) {
    if (auto *instance = manager.getPluginInstance(restore.pluginId)) {
      try {
        juce::MemoryBlock capturedState;
        instance->getStateInformation(capturedState);
        if (!capturedState.isEmpty()) {
          const auto patchYaml =
              proj->root().getChildFile("patches").getChildFile("patch.yaml");
          const auto stateBin = proj->root()
                                    .getChildFile("patches")
                                    .getChildFile("state")
                                    .getChildFile("patch.bin");
          const std::string patchName =
              !proj->data().name.empty()
                  ? proj->data().name
                  : proj->root().getFileName().toStdString();
          project::PatchIO::writePatch(patchYaml, stateBin, restore.description,
                                       capturedState, patchName);
          proj->data().patchYaml = "patches/patch.yaml";
          project::ProjectIO::save(*proj);
        }
      } catch (...) {
        // Non-fatal: measurement still proceeds even if snapshot write fails.
      }
    }
  }

  const int sampleRate = static_cast<int>(manager.getCurrentSampleRate());
  const int blockSize = manager.getCurrentBlockSize();

  // Load articulations and run probes (Range, RR, Dynamics, Velocity Zones)
  // when enabled.
  const bool doRangeProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeRange);
  const bool doRrProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeRoundRobins);
  const bool doDynamicsProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeDynamics);
  const bool doVelocityZoneProbe =
      !args.noProbe && (batchInst == nullptr || batchInst->probeVelocityZones);

  std::vector<schemas::Articulation> articulations;
  std::vector<measure::VelocityZoneProfile> velocityZoneProfiles;
  std::vector<measure::Cc1ZoneProfile> cc1ZoneProfiles;
  const auto runDir = args.sync ? syncRunDir : makeUniqueRunDir(*proj);
  std::set<std::string> newlyRecordedCellIds;
  try {
    std::vector<std::pair<juce::File, schemas::Articulation>> loadedArts;
    for (const auto &artFile : proj->articulationFiles()) {
      auto art = io::YamlIO::load(artFile).as<schemas::Articulation>();
      if (art.name.empty())
        art.name = artFile.getFileNameWithoutExtension().toStdString();

      if (batchInst != nullptr && !schemas::matchesArticulationFilters(
                                      art.name, batchInst->articulationInclude,
                                      batchInst->articulationExclude)) {
        continue;
      }
      loadedArts.emplace_back(artFile, std::move(art));
    }

    if (restore.patchApplied && !loadedArts.empty()) {
      waitForSamplePreloadSettle(manager, restore.pluginId, pluginName,
                                 loadedArts, keyswitchNotes, sampleRate,
                                 blockSize, out);
    }

    const std::string instLabel =
        (batchInst != nullptr && !batchInst->instrument.empty())
            ? batchInst->instrument
            : (!proj->data().name.empty()
                   ? proj->data().name
                   : projectDir.getFileName().toStdString());
    const std::string runTag =
        instLabel.empty() ? "[run-one] " : ("[run-one: " + instLabel + "] ");

    const int totalLoadedArts = static_cast<int>(loadedArts.size());
    int probeArtIdx = 0;
    for (auto &[artFile, art] : loadedArts) {
      ++probeArtIdx;
      const auto artKey = measure::sanitiseArticulationKey(art.name);
      const SyncArtNeed artNeed =
          (args.sync && syncNeedByKey.count(artKey) > 0)
              ? syncNeedByKey.at(artKey)
              : SyncArtNeed{doRangeProbe, doRrProbe, doDynamicsProbe,
                            doVelocityZoneProbe, doVelocityZoneProbe,
                            !args.noProbe};

      const bool artDoRange = args.sync ? artNeed.range : doRangeProbe;
      const bool artDoRr = args.sync ? artNeed.rr : doRrProbe;
      const bool artDoDynamics = args.sync ? artNeed.dynamics : doDynamicsProbe;
      const bool artDoVelZones =
          args.sync ? artNeed.velZones : doVelocityZoneProbe;
      const bool artDoCc1Zones =
          args.sync ? artNeed.cc1Zones : doVelocityZoneProbe;
      const bool artDoLegatoHold = args.sync ? artNeed.legatoHold : !args.noProbe;

      if (artDoRange || artDoRr || artDoDynamics || artDoVelZones ||
          artDoCc1Zones) {
        out << runTag << "Probing articulation " << probeArtIdx << "/"
            << totalLoadedArts << " '" << art.name << "' ("
            << schemas::toString(art.type) << ")...\n";
        out.flush();
      }

      bool modified = false;
      if (args.sync && syncArticulationToCurrentDefaults(art))
        modified = true;

      bool rangeFound = !artDoRange;

      if (artDoRange) {
        out << runTag << "Probing range for '" << art.name << "'...\n";
        measure::RangeProber::Options ropts;
        ropts.sampleRate = sampleRate;
        ropts.blockSize = std::max(64, blockSize);
        ropts.excludedNotes = keyswitchNotes;
        auto r =
            measure::RangeProber::probe(manager, restore.pluginId, art, ropts);

        bool detectedAsTwoNoteTrill = false;
        if (!r.found && art.type != schemas::ArticulationType::Trill) {
          // Fallback: some patches (e.g. CSS Trill / Legato Trill) stay
          // silent on a single note and only sound when two notes are
          // pressed in quick succession.  Retry as a 2-note trill.
          auto trillProbeArt = art;
          trillProbeArt.type = schemas::ArticulationType::Trill;
          const auto trillRes = measure::RangeProber::probe(
              manager, restore.pluginId, trillProbeArt, ropts);
          if (trillRes.found) {
            // Re-verify single-note silence before reclassifying as Trill:
            // if the plugin was still asynchronously preloading samples
            // during the first probe (e.g. Opus / SINE), a single note
            // will now sound and the original articulation type is valid.
            const auto singleRetry = measure::RangeProber::probe(
                manager, restore.pluginId, art, ropts);
            if (singleRetry.found) {
              r = singleRetry;
            } else {
              r = trillRes;
              detectedAsTwoNoteTrill = true;
              art.type = schemas::ArticulationType::Trill;
              schemas::LegatoConfig lc;
              lc.holdFirstMs = 15;
              lc.intervals = {2};
              lc.directions = {schemas::LegatoDirection::Up};
              art.legato = lc;
            }
          }
        }

        if (r.found) {
          rangeFound = true;
          art.range.low = r.low;
          art.range.high = r.high;
          art.range.step = r.step;
          art.soundingOffsetSemitones = r.soundingOffsetSemitones;
          modified = true;
          out << "  range: " << art.range.low << ".." << art.range.high
              << " (step " << art.range.step << ")"
              << (detectedAsTwoNoteTrill ? " (2-note trill)" : "");
          if (art.soundingOffsetSemitones != 0)
            out << " (sounding " << (art.soundingOffsetSemitones > 0 ? "+" : "")
                << art.soundingOffsetSemitones << " st)";
          out << "\n";
        } else {
          out << "  no sound detected (skipping RR & dynamics probe)\n";
        }
      }

      if (batchInst != nullptr && (!args.sync || args.reprobe)) {
        const auto artBefore = art;
        const bool cc1Locked = measure::prefixSetsController(art.prefix, 1) ||
                               (batchInst->cc1OffForShorts &&
                                art.type == schemas::ArticulationType::Short);
        const bool cc11Locked = measure::prefixSetsController(art.prefix, 11);
        schemas::applySamplingProfileConfig(art, activeProfile, cc1Locked,
                                            cc11Locked);
        if (!batchInst->velocities.empty())
          art.velocitiesOverride = batchInst->velocities;
        if (!cc1Locked && !batchInst->cc1.empty())
          art.cc1Override = batchInst->cc1;
        if (!cc11Locked && !batchInst->cc11.empty())
          art.cc11Override = batchInst->cc11;
        if (batchInst->stepOverride > 0)
          art.range.step = batchInst->stepOverride;
        if (art != artBefore)
          modified = true;
      }

      if (artDoRr && rangeFound) {
        out << runTag << "Probing round-robins for '" << art.name << "'...\n";
        try {
          check::RoundRobinCheck::Options rrOpts;
          rrOpts.sampleRate = sampleRate;
          rrOpts.blockSize = blockSize;
          const int probeNote =
              pickSafeMidNote(art.range.low, art.range.high, keyswitchNotes);
          const auto rr = check::RoundRobinCheck::run(
              manager, restore.pluginId, art, probeNote, 100, rrOpts);

          schemas::RoundRobinReport report;
          report.count = rr.variantCount;
          report.ordering =
              check::RoundRobinCheck::orderingToString(rr.ordering);
          report.hitsProbed = rr.hitsProbed;
          report.strikes = rr.strikes;
          report.hitMaxWithoutStrike = rr.hitMaxWithoutStrike;
          report.lastProbedAt = nowUtcIso();
          art.roundRobin = report;

          int suggestedReps = rr.suggestedRepetitions;
          if (art.type == schemas::ArticulationType::Legato) {
            check::RoundRobinCheck::Options transOpts = rrOpts;
            transOpts.legatoTransition = true;
            const auto rrTrans = check::RoundRobinCheck::run(
                manager, restore.pluginId, art, probeNote, 100, transOpts);

            schemas::RoundRobinReport transReport;
            transReport.count = rrTrans.variantCount;
            transReport.ordering =
                check::RoundRobinCheck::orderingToString(rrTrans.ordering);
            transReport.hitsProbed = rrTrans.hitsProbed;
            transReport.strikes = rrTrans.strikes;
            transReport.hitMaxWithoutStrike = rrTrans.hitMaxWithoutStrike;
            transReport.lastProbedAt = nowUtcIso();
            art.roundRobinTransition = transReport;

            suggestedReps =
                std::max(rr.suggestedRepetitions, rrTrans.suggestedRepetitions);
            out << "  RR: " << rr.variantCount << "x attack (" << report.ordering
                << "), " << rrTrans.variantCount << "x transition ("
                << transReport.ordering << ")\n";
          } else {
            out << "  RR: " << rr.variantCount << " (" << report.ordering
                << ")\n";
          }

          if (batchInst != nullptr && activeProfile.maxRepetitions > 0) {
            art.repetitionsOverride =
                std::clamp(suggestedReps, 1, activeProfile.maxRepetitions);
          } else if (!art.repetitionsOverride.has_value() || args.reprobe) {
            art.repetitionsOverride = suggestedReps;
          }
          modified = true;
        } catch (const std::exception &e) {
          out << "  RR probe warning: " << e.what() << "\n";
        }
      }

      if (artDoDynamics && rangeFound) {
        const auto &effVels = art.velocitiesOverride.has_value()
                                  ? *art.velocitiesOverride
                                  : proj->data().measurementDefaults.velocities;
        const auto &effCc1 = art.cc1Override.has_value()
                                 ? *art.cc1Override
                                 : proj->data().measurementDefaults.cc1Values;

        // Never prune velocities on Legato articulations: orchestral libraries
        // commonly control sustain/legato loudness via CC1 while velocity
        // selects legato transition speed / portamento, which a single-note
        // dynamics probe cannot observe.
        const bool canProbeVel =
            effVels.size() > 1 && art.type != schemas::ArticulationType::Legato;
        const bool canProbeCc1 =
            effCc1.size() > 1 && std::none_of(effCc1.begin(), effCc1.end(),
                                              [](int v) { return v < 0; });

        if (canProbeVel || canProbeCc1) {
          out << runTag << "Probing dynamics sensitivity for '" << art.name
              << "'...\n";
          measure::DynamicsProber::Options dopts;
          dopts.sampleRate = sampleRate;
          dopts.blockSize = std::max(64, blockSize);
          dopts.velocities = effVels;
          dopts.cc1Values = effCc1;
          dopts.probeVelocity = canProbeVel;
          dopts.probeCc1 = canProbeCc1;
          dopts.excludedNotes = keyswitchNotes;
          if (art.roundRobin.has_value())
            dopts.roundRobinCount = art.roundRobin->count;

          const auto dr = measure::DynamicsProber::probe(
              manager, restore.pluginId, art, dopts);
          if (dr.velocityProbed && !dr.velocitySensitive &&
              effVels.size() > 1) {
            art.velocitiesOverride =
                std::vector<int>{effVels[effVels.size() / 2]};
            modified = true;
            out << "  pruned velocity axis to single value: "
                << art.velocitiesOverride->front() << "\n";
          }
          if (dr.cc1Probed && !dr.cc1Sensitive && effCc1.size() > 1) {
            art.cc1Override = std::vector<int>{effCc1[effCc1.size() / 2]};
            modified = true;
            out << "  pruned CC1 axis to single value: "
                << art.cc1Override->front() << "\n";
          }
        }
      }

      if (artDoVelZones &&
          art.type != schemas::ArticulationType::Legato && rangeFound) {
        const auto &effVels = art.velocitiesOverride.has_value()
                                  ? *art.velocitiesOverride
                                  : proj->data().measurementDefaults.velocities;
        if (effVels.size() > 1) {
          out << runTag << "Probing adaptive velocity dependence for '"
              << art.name << "'...\n";
          try {
            measure::VelocityZoneProber::AdaptiveOptions aopts;
            aopts.sampleRate = sampleRate;
            aopts.blockSize = std::max(64, blockSize);
            aopts.roundRobinCount =
                art.roundRobin.has_value() ? art.roundRobin->count : 0;
            aopts.minStepMs = 15.0;
            aopts.minPeakDbfs = -62.0;
            aopts.refineBoundaries = true;
            aopts.forceFullSweep = false;
            aopts.excludedNotes = keyswitchNotes;

            const auto ares = measure::VelocityZoneProber::probeAdaptive(
                manager, restore.pluginId, art, aopts);

            if (ares.gatePassed &&
                ares.model.kind ==
                    measure::VelocityZoneProber::VelocityModelKind::Zones &&
                ares.model.zones.size() >= 2) {
              out << "  adaptive velocity zones: ";
              for (std::size_t zi = 0; zi < ares.model.zones.size(); ++zi) {
                const auto &z = ares.model.zones[zi];
                if (zi > 0)
                  out << ", ";
                out << "v" << z.minVelocity << "-" << z.maxVelocity << " (~"
                    << std::fixed << std::setprecision(0) << z.medianDelayMs
                    << " ms)";
              }
              out << "\n";

              measure::VelocityZoneProfile vzProfile;
              vzProfile.articulationKey =
                  measure::sanitiseArticulationKey(art.name);
              vzProfile.articulationName = art.name;
              vzProfile.probeNote =
                  ares.sweepPitches.empty() ? 60 : ares.sweepPitches.front();
              vzProfile.startNote = vzProfile.probeNote;
              vzProfile.points = ares.sweepPoints;
              vzProfile.zones = ares.model.zones;
              velocityZoneProfiles.push_back(std::move(vzProfile));

              const auto repVels =
                  measure::representativeVelocitiesForZones(ares.model.zones);
              if (repVels.size() >= 2) {
                art.velocitiesOverride = repVels;
                modified = true;
                out << "  set measurement velocities from zones: [";
                for (std::size_t vi = 0; vi < repVels.size(); ++vi) {
                  if (vi > 0)
                    out << ", ";
                  out << repVels[vi];
                }
                out << "]\n";
              }
            } else if (ares.gatePassed &&
                       ares.model.kind == measure::VelocityZoneProber::
                                              VelocityModelKind::LinearRamp) {
              out << "  continuous velocity ramp detected (slope=" << std::fixed
                  << std::setprecision(2) << ares.model.linearSlopeMsPerVel
                  << " ms/vel); keeping multi-velocity sweep.\n";
            } else {
              out << "  velocity timing flat (" << ares.gateReason << ")\n";
            }
          } catch (const std::exception &e) {
            out << "  adaptive velocity probe warning: " << e.what() << "\n";
          }
        }
      }

      if (artDoVelZones &&
          art.type == schemas::ArticulationType::Legato && rangeFound) {
        out << runTag << "Probing velocity zones for '" << art.name << "'...\n";
        try {
          measure::VelocityZoneProber::Options vzOpts;
          vzOpts.sampleRate = sampleRate;
          vzOpts.blockSize = std::max(64, blockSize);
          vzOpts.excludedNotes = keyswitchNotes;
          if (art.roundRobin.has_value() && art.roundRobin->count >= 2)
            vzOpts.repetitionsPerVelocity = std::min(art.roundRobin->count, 3);

          auto vzProfile = measure::VelocityZoneProber::probe(
              manager, restore.pluginId, art, vzOpts);

          if (!vzProfile.zones.empty()) {
            out << "  velocity zones: ";
            for (std::size_t zi = 0; zi < vzProfile.zones.size(); ++zi) {
              const auto &z = vzProfile.zones[zi];
              if (zi > 0)
                out << ", ";
              out << z.minVelocity << "-" << z.maxVelocity << " (~"
                  << static_cast<int>(std::lround(z.medianDelayMs)) << " ms)";
            }
            out << "\n";

            if (vzProfile.attackZones.size() >= 2) {
              out << "  attack velocity zones: ";
              for (std::size_t zi = 0; zi < vzProfile.attackZones.size(); ++zi) {
                const auto &z = vzProfile.attackZones[zi];
                if (zi > 0)
                  out << ", ";
                out << z.minVelocity << "-" << z.maxVelocity << " (~"
                    << static_cast<int>(std::lround(z.medianDelayMs)) << " ms)";
              }
              out << "\n";
            }

            // Adapt measurement velocities to 1 representative midpoint per
            // detected zone (only when the profile/project has > 1 velocity,
            // so 1-velocity survey profiles are never expanded).
            const auto &effVels =
                art.velocitiesOverride.has_value()
                    ? *art.velocitiesOverride
                    : proj->data().measurementDefaults.velocities;
            if (effVels.size() > 1) {
              auto repVels =
                  measure::representativeVelocitiesForZones(vzProfile.zones);
              // Ensure every detected Legato Attack zone has at least one
              // sampled velocity inside its [min, max] range.
              if (vzProfile.attackZones.size() >= 2) {
                for (const auto &az : vzProfile.attackZones) {
                  const bool covered = std::any_of(
                      repVels.begin(), repVels.end(), [&](int v) {
                        return v >= az.minVelocity && v <= az.maxVelocity;
                      });
                  if (!covered) {
                    const int mid =
                        std::clamp((az.minVelocity + az.maxVelocity) / 2, 1, 127);
                    repVels.push_back(mid);
                  }
                }
                std::sort(repVels.begin(), repVels.end());
                repVels.erase(std::unique(repVels.begin(), repVels.end()),
                              repVels.end());
              }
              if (!repVels.empty()) {
                art.velocitiesOverride = repVels;
                modified = true;
                out << "  adapted velocities to zones: ";
                for (std::size_t vi = 0; vi < repVels.size(); ++vi) {
                  if (vi > 0)
                    out << ", ";
                  out << repVels[vi];
                }
                out << "\n";
              }
            }
          } else {
            out << "  velocity zones: no valid points detected\n";
          }

          if (!vzProfile.points.empty())
            velocityZoneProfiles.push_back(std::move(vzProfile));
        } catch (const std::exception &e) {
          out << "  velocity zone probe warning: " << e.what() << "\n";
        }
      }

      if (args.sync && !artDoVelZones) {
        if (const auto vit = existingVelByKey.find(artKey);
            vit != existingVelByKey.end())
          velocityZoneProfiles.push_back(vit->second);
      }

      if (artDoCc1Zones && rangeFound) {
        const auto &effCc1 = art.cc1Override.has_value()
                                 ? *art.cc1Override
                                 : proj->data().measurementDefaults.cc1Values;
        const bool isCc1DrivenType =
            (art.type == schemas::ArticulationType::Legato ||
             art.type == schemas::ArticulationType::Sustain);
        const bool canProbeCc1Zones =
            !effCc1.empty() &&
            (effCc1.size() > 1 || isCc1DrivenType) &&
            std::none_of(effCc1.begin(), effCc1.end(),
                         [](int v) { return v < 0; });
        if (canProbeCc1Zones) {
          out << runTag << "Probing adaptive CC1 zones for '" << art.name
              << "'...\n";
          try {
            measure::Cc1ZoneProber::AdaptiveOptions copts;
            copts.sampleRate = sampleRate;
            copts.blockSize = std::max(64, blockSize);
            copts.roundRobinCount =
                art.roundRobin.has_value() ? art.roundRobin->count : 0;
            copts.minStepMs = 10.0;
            copts.minPeakDbfs = -62.0;
            copts.refineBoundaries = true;
            copts.excludedNotes = keyswitchNotes;

            const auto cres = measure::Cc1ZoneProber::probeAdaptive(
                manager, restore.pluginId, art, copts);

            const bool isLegatoArt =
                (art.type == schemas::ArticulationType::Legato);
            const bool transHasZones =
                cres.gatePassed &&
                cres.model.kind ==
                    measure::Cc1ZoneProber::Cc1ModelKind::Zones &&
                cres.model.zones.size() >= 2;
            const bool transHasRamp =
                cres.gatePassed &&
                cres.model.kind ==
                    measure::Cc1ZoneProber::Cc1ModelKind::LinearRamp;
            const bool atkHasZones =
                isLegatoArt && cres.attackGatePassed &&
                cres.attackModel.kind ==
                    measure::Cc1ZoneProber::Cc1ModelKind::Zones &&
                cres.attackModel.zones.size() >= 2;
            const bool atkHasRamp =
                isLegatoArt && cres.attackGatePassed &&
                cres.attackModel.kind ==
                    measure::Cc1ZoneProber::Cc1ModelKind::LinearRamp;

            if (transHasZones || transHasRamp || atkHasZones || atkHasRamp) {
              if (transHasZones) {
                out << "  adaptive CC1 zones: ";
                for (std::size_t zi = 0; zi < cres.model.zones.size(); ++zi) {
                  const auto &z = cres.model.zones[zi];
                  if (zi > 0)
                    out << ", ";
                  out << "CC1 " << z.minCc1 << "-" << z.maxCc1 << " (~"
                      << std::fixed << std::setprecision(0) << z.medianDelayMs
                      << " ms)";
                }
                out << "\n";
              } else if (transHasRamp) {
                out << "  continuous CC1 ramp detected (slope=" << std::fixed
                    << std::setprecision(2) << cres.model.linearSlopeMsPerCc1
                    << " ms/CC1)\n";
              }
              if (atkHasZones) {
                out << "  attack CC1 zones: ";
                for (std::size_t zi = 0; zi < cres.attackModel.zones.size();
                     ++zi) {
                  const auto &z = cres.attackModel.zones[zi];
                  if (zi > 0)
                    out << ", ";
                  out << "CC1 " << z.minCc1 << "-" << z.maxCc1 << " (~"
                      << std::fixed << std::setprecision(0) << z.medianDelayMs
                      << " ms)";
                }
                out << "\n";
              } else if (atkHasRamp) {
                out << "  continuous attack CC1 ramp detected (slope="
                    << std::fixed << std::setprecision(2)
                    << cres.attackModel.linearSlopeMsPerCc1 << " ms/CC1)\n";
              }

              measure::Cc1ZoneProfile czProfile;
              czProfile.articulationKey =
                  measure::sanitiseArticulationKey(art.name);
              czProfile.articulationName = art.name;
              czProfile.probeNote =
                  cres.sweepPitches.empty() ? 60 : cres.sweepPitches.front();
              czProfile.startNote = czProfile.probeNote;
              if (isLegatoArt) {
                const int lo = std::clamp(
                    std::min(art.range.low, art.range.high), 0, 127);
                const int hi = std::clamp(
                    std::max(art.range.low, art.range.high), 0, 127);
                if (czProfile.probeNote - 2 >= lo &&
                    keyswitchNotes.count(czProfile.probeNote - 2) == 0)
                  czProfile.startNote = czProfile.probeNote - 2;
                else if (czProfile.probeNote + 2 <= hi &&
                         keyswitchNotes.count(czProfile.probeNote + 2) == 0)
                  czProfile.startNote = czProfile.probeNote + 2;
              }
              czProfile.points = cres.sweepPoints;
              czProfile.zones = cres.model.zones;
              if (isLegatoArt) {
                czProfile.attackPoints = cres.attackSweepPoints;
                czProfile.attackZones = cres.attackModel.zones;
              }
              cc1ZoneProfiles.push_back(std::move(czProfile));

              std::vector<int> repCc1;
              if (transHasZones) {
                repCc1 =
                    measure::representativeCc1ValuesForZones(cres.model.zones);
              } else if (transHasRamp && effCc1.size() <= 1) {
                repCc1 = {32, 80, 120};
              }
              if (atkHasZones) {
                if (repCc1.empty()) {
                  repCc1 = measure::representativeCc1ValuesForZones(
                      cres.attackModel.zones);
                } else {
                  for (const auto &az : cres.attackModel.zones) {
                    const bool covered = std::any_of(
                        repCc1.begin(), repCc1.end(), [&](int c) {
                          return c >= az.minCc1 && c <= az.maxCc1;
                        });
                    if (!covered) {
                      const int loC = std::clamp(az.minCc1, 1, 127);
                      const int hiC = std::clamp(az.maxCc1, loC, 127);
                      repCc1.push_back(std::clamp((loC + hiC) / 2, 1, 127));
                    }
                  }
                  std::sort(repCc1.begin(), repCc1.end());
                  repCc1.erase(std::unique(repCc1.begin(), repCc1.end()),
                               repCc1.end());
                }
              } else if (atkHasRamp && repCc1.empty() && effCc1.size() <= 1) {
                repCc1 = {32, 80, 120};
              }

              if (repCc1.size() >= 2) {
                art.cc1Override = repCc1;
                modified = true;
                out << "  set measurement CC1s from zones: [";
                for (std::size_t ci = 0; ci < repCc1.size(); ++ci) {
                  if (ci > 0)
                    out << ", ";
                  out << repCc1[ci];
                }
                out << "]\n";
              }
            } else {
              out << "  CC1 timing flat (" << cres.gateReason << ")\n";
            }
          } catch (const std::exception &e) {
            out << "  adaptive CC1 probe warning: " << e.what() << "\n";
          }
        }
      }

      if (args.sync && !artDoCc1Zones) {
        if (const auto cit = existingCc1ByKey.find(artKey);
            cit != existingCc1ByKey.end())
          cc1ZoneProfiles.push_back(cit->second);
      }

      // Single-render held-note polyphony check for Legato articulations:
      // detects polyphonic sustains misclassified as `type: legato` where Note 1
      // stays sustained alongside Note 2 instead of being cut off.
      if (artDoLegatoHold && rangeFound &&
          art.type == schemas::ArticulationType::Legato) {
        measure::RangeProber::Options popts;
        popts.sampleRate = sampleRate;
        popts.blockSize = std::max(64, blockSize);
        popts.excludedNotes = keyswitchNotes;
        const auto polyWavFile =
            runDir.getChildFile("polyphonic_legato_" + artKey + ".wav");
        popts.polyphonyDumpWavFile = polyWavFile;
        const auto poly = measure::RangeProber::probeLegatoPolyphony(
            manager, restore.pluginId, art, popts);
        const auto polyFile = runDir.getChildFile("polyphonic_legato.yaml");
        YAML::Node polyMap(YAML::NodeType::Map);
        if (polyFile.existsAsFile()) {
          try {
            const auto loaded = io::YamlIO::load(polyFile);
            if (loaded && loaded.IsMap())
              polyMap = loaded;
          } catch (...) {
          }
        }
        if (poly.probed && poly.isPolyphonic) {
          const int retPct = static_cast<int>(
              std::lround(100.0 * static_cast<double>(poly.note1Retention)));
          const int n2Pct = static_cast<int>(
              std::lround(100.0 * static_cast<double>(poly.note2Ratio)));
          const std::string msg =
              "Polyphonic patch classified as legato (Note 1 stayed at " +
              std::to_string(retPct) +
              "% while Note 2 played) — switch type to sustain";
          out << "  ERROR: " << msg << " [n1=" << poly.note1
              << "->n2=" << poly.note2 << ", n2=" << n2Pct << "%, wav="
              << polyWavFile.getFullPathName().toStdString() << "]\n";
          out.flush();
          polyMap[artKey] = msg;
          try {
            io::YamlIO::saveAtomic(polyFile, polyMap);
          } catch (...) {
          }
        } else if (poly.probed) {
          if (polyWavFile.existsAsFile())
            polyWavFile.deleteFile();
          if (polyMap[artKey]) {
            polyMap.remove(artKey);
            try {
              io::YamlIO::saveAtomic(polyFile, polyMap);
            } catch (...) {
            }
          }
        }
      }

      // Adaptive note-2 hold duration for Legato: probe one worst-case
      // transition (slowest velocity + wide leap) with a generous 4.5 s hold,
      // then size hold_second_ms = clamp(ceil_100(onset + 800 ms), 1000, 4500).
      // Cuts render time on fast/normal legatos while preventing truncation on
      // multi-second glissandos/portamentos.
      if (artDoLegatoHold && rangeFound &&
          art.type == schemas::ArticulationType::Legato &&
          art.legato.has_value()) {
        try {
          const auto &effVels = art.velocitiesOverride.has_value()
                                    ? *art.velocitiesOverride
                                    : proj->data().measurementDefaults.velocities;
          const auto &effCc1 = art.cc1Override.has_value()
                                   ? *art.cc1Override
                                   : proj->data().measurementDefaults.cc1Values;
          const auto &effCc11 = art.cc11Override.has_value()
                                    ? *art.cc11Override
                                    : proj->data().measurementDefaults.cc11Values;

          const int probeVel =
              effVels.empty()
                  ? 64
                  : *std::min_element(effVels.begin(), effVels.end());
          const int probeCc1 = effCc1.empty() ? 80 : effCc1.front();
          const int probeCc11 = effCc11.empty() ? 127 : effCc11.front();

          const int lo = std::clamp(std::min(art.range.low, art.range.high), 0, 127);
          const int hi = std::clamp(std::max(art.range.low, art.range.high), 0, 127);
          const int mid = (lo + hi) / 2;

          int startNote = -1;
          int destNote = -1;
          for (const int span : {7, 5, 2}) {
            const int candStart = std::clamp(mid - span / 2, lo, std::max(lo, hi - span));
            const int candDest = candStart + span;
            if (candDest <= hi && keyswitchNotes.count(candStart) == 0 &&
                keyswitchNotes.count(candDest) == 0) {
              startNote = candStart;
              destNote = candDest;
              break;
            }
          }

          if (startNote >= 0 && destNote >= 0) {
            auto probeArt = art;
            probeArt.legato->holdSecondMs = 4500;

            measure::Cell probeCell;
            probeCell.articulationName = probeArt.name;
            probeCell.midiNote = destNote;
            probeCell.previousNote = startNote;
            probeCell.direction = schemas::LegatoDirection::Up;
            probeCell.velocity = std::clamp(probeVel, 1, 127);
            probeCell.cc1 = probeCc1;
            probeCell.cc11 = probeCc11;

            measure::StrategyConfig scfg;
            scfg.articulation = probeArt;
            scfg.sampleRate = sampleRate;
            scfg.pdcSamples = 0;

            auto strat = measure::makeStrategy(schemas::ArticulationType::Legato);
            const auto prep = strat->prepare(probeCell, scfg);

            juce::MidiBuffer midi;
            const int bodyOffset = measure::appendPrefix(midi, probeArt, 0, sampleRate);
            constexpr int ch = 1;
            if (probeCc1 >= 0 && !measure::prefixSetsController(probeArt.prefix, 1))
              midi.addEvent(juce::MidiMessage::controllerEvent(ch, 1, probeCc1), bodyOffset);
            if (probeCc11 >= 0 && !measure::prefixSetsController(probeArt.prefix, 11))
              midi.addEvent(juce::MidiMessage::controllerEvent(ch, 11, probeCc11), bodyOffset);
            for (const auto meta : prep.midi)
              midi.addEvent(meta.getMessage(), meta.samplePosition + bodyOffset);

            measure::OfflineRenderer::Options ropts;
            ropts.sampleRate = sampleRate;
            ropts.blockSize = std::max(64, blockSize);
            ropts.numChannels = 2;
            const auto fullAudio = measure::OfflineRenderer::render(
                manager, restore.pluginId, midi,
                bodyOffset + prep.totalSamples, ropts);

            const int avail = std::max(0, fullAudio.getNumSamples() - bodyOffset);
            juce::AudioBuffer<float> bodyAudio(std::min(2, fullAudio.getNumChannels()),
                                               std::max(1, avail));
            bodyAudio.clear();
            for (int c = 0; c < bodyAudio.getNumChannels(); ++c)
              if (avail > 0)
                bodyAudio.copyFrom(c, 0, fullAudio, c, bodyOffset, avail);

            const auto metrics = strat->extract(bodyAudio, prep, scfg);
            const auto mread = measure::toMetricsRead(metrics);

            if (!analysis::isSilentCell(mread)) {
              if (const auto onsetMs = analysis::pickPrimaryMetric(probeArt, mread);
                  onsetMs.has_value() && *onsetMs >= 0.0) {
                const int targetHoldMs = std::clamp(
                    static_cast<int>(std::ceil((*onsetMs + 800.0) / 100.0)) * 100,
                    1000, 4500);
                if (targetHoldMs != art.legato->holdSecondMs) {
                  art.legato->holdSecondMs = targetHoldMs;
                  modified = true;
                }
                out << "  adaptive legato hold_second_ms: " << targetHoldMs
                    << " ms (probed v=" << probeVel << " onset ~"
                    << std::fixed << std::setprecision(0) << *onsetMs << " ms)\n";
              }
            }

            measure::OfflineRenderer::FlushOptions fopts;
            fopts.sampleRate = sampleRate;
            fopts.blockSize = std::max(64, blockSize);
            fopts.numChannels = 2;
            fopts.thresholdDbfs = -70.0f;
            fopts.holdMs = 50.0;
            fopts.maxFlushMs = 2000.0;
            measure::OfflineRenderer::flushTail(manager, restore.pluginId, fopts);
          }
        } catch (const std::exception &e) {
          out << "  adaptive legato hold probe warning: " << e.what() << "\n";
        }
      }

      // Smart pruning (when enabled on the active sampling profile, e.g. the
      // built-in "smart" profile or a custom profile with `smart_pruning: true`):
      // cap redundant repetitions on wide multi-zone articulations and gently
      // coarsen pitch step if measurement cells still exceed the target ceiling.
      const bool hasExplicitStepOverride =
          batchInst != nullptr && batchInst->stepOverride > 0;
      if (batchInst != nullptr && activeProfile.smartPruning && rangeFound) {
        const bool allowAdaptive =
            !activeProfile.adaptiveRepetitions.has_value() ||
            *activeProfile.adaptiveRepetitions;
        const auto sp = measure::applySmartPruning(
            art, proj->data().measurementDefaults, allowAdaptive,
            /*allowStepCoarsen*/ !hasExplicitStepOverride);
        if (sp.modified) {
          modified = true;
          out << "  smart pruning: " << sp.oldCells << " -> " << sp.newCells
              << " cells";
          if (sp.newWarmups != sp.oldWarmups)
            out << " (warmups " << sp.oldWarmups << " -> " << sp.newWarmups << ")";
          if (sp.newReps != sp.oldReps)
            out << " (reps " << sp.oldReps << " -> " << sp.newReps << ")";
          if (sp.newStep != sp.oldStep)
            out << " (step " << sp.oldStep << " -> " << sp.newStep << ")";
          if (sp.enabledAdaptiveRep)
            out << " (adaptive_repetitions on)";
          out << "\n";
        }
      }

      // When probing is enabled and the articulation would yield fewer than 50
      // measurement samples (common for RR=1 sustains or narrow-range patches),
      // decrease range.step (down to 1) to aim for >= 50 samples.
      const bool isSurveyProfile =
          batchInst != nullptr &&
          schemas::normalizeSamplingProfileName(batchInst->samplingProfile) ==
              "survey";
      if (!args.noProbe && rangeFound && !isSurveyProfile &&
          !hasExplicitStepOverride) {
        const int oldStep = art.range.step;
        if (measure::densifyRangeStepForMinSamples(
                art, proj->data().measurementDefaults, 50)) {
          modified = true;
          const int newCells =
              measure::estimateArticulationRun(
                  art, proj->data().measurementDefaults)
                  .measurementCells;
          out << "  densified pitch step " << oldStep << " -> "
              << art.range.step << " (target >= 50 samples; now " << newCells
              << ")\n";
        }
      }

      if (modified)
        io::YamlIO::saveAtomic(artFile, YAML::Node(art));

      articulations.push_back(std::move(art));
    }

    if (articulations.empty()) {
      manager.unloadPlugin(restore.pluginId);
      const std::string msg =
          "No articulations matched include/exclude filters.";
      err << "[run-one] Error: " << msg << "\n";
      writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
      return 1;
    }

    // Run headless measurement pipeline.
    measure::Pipeline::Settings settings;
    settings.outDir = runDir;
    settings.articulations = std::move(articulations);
    settings.measurementDefaults = proj->data().measurementDefaults;
    settings.pluginId = restore.pluginId;
    settings.sampleRate = sampleRate;
    settings.blockSize = blockSize;
    settings.pluginName = pluginName;
    settings.pluginVersion = restore.description.version.toStdString();
    settings.pluginPath = restore.description.fileOrIdentifier.toStdString();

    measure::Pipeline pipeline(std::move(settings), manager);
    if (args.sync) {
      const auto pruneStats =
          pruneObsoleteCellsInRunDir(runDir, pipeline.cells(), /*dryRun=*/false);
      out << "[sync] Pruned " << pruneStats.prunedManifestCells << " cell(s) (+"
          << pruneStats.prunedOrphanFiles << " orphan(s)), kept "
          << pruneStats.keptCells << ", recording " << pruneStats.missingCells
          << " missing cell(s)"
          << (pruneStats.rearmedWarmups > 0
                  ? (" (re-armed " + std::to_string(pruneStats.rearmedWarmups) +
                     " warmup(s))")
                  : std::string())
          << (pruneStats.prunedManualAnchors > 0
                  ? (" [WARNING: pruned " +
                     std::to_string(pruneStats.prunedManualAnchors) +
                     " manual anchor(s)]")
                  : std::string())
          << ".\n";
      out.flush();
    }
    const int totalCells = static_cast<int>(pipeline.cells().size());
    std::map<std::string, std::string> cellIdToArt;
    std::map<std::string, int> cellsPerArt;
    for (const auto &c : pipeline.cells()) {
      cellIdToArt.emplace(measure::cellId(c), c.articulationName);
      ++cellsPerArt[c.articulationName];
    }
    const int totalArticulations = static_cast<int>(cellsPerArt.size());
    std::map<std::string, int> donePerArt;
    int completedArticulations = 0;
    int completedCells = 0;
    int prunedCellsCount = 0;
    pipeline.onCellComplete = [&](const std::string &cellId,
                                  schemas::CellStatus status) {
      ++completedCells;
      if (status == schemas::CellStatus::Done)
        newlyRecordedCellIds.insert(cellId);
      if (status == schemas::CellStatus::Pruned)
        ++prunedCellsCount;
      std::string finishedArtName;
      if (const auto it = cellIdToArt.find(cellId); it != cellIdToArt.end()) {
        const auto &artName = it->second;
        if (++donePerArt[artName] == cellsPerArt[artName]) {
          ++completedArticulations;
          finishedArtName = artName;
        }
      }
      const double pct = totalCells > 0
                             ? (100.0 * static_cast<double>(completedCells) /
                                static_cast<double>(totalCells))
                             : 100.0;
      const std::string prunedSuffix =
          prunedCellsCount > 0
              ? (", pruned " + std::to_string(prunedCellsCount))
              : std::string();
      if (!finishedArtName.empty()) {
        out << runTag << "Articulation " << completedArticulations << "/"
            << totalArticulations << " '" << finishedArtName << "' complete ("
            << completedCells << "/" << totalCells << " cells" << prunedSuffix
            << ", " << std::fixed << std::setprecision(1) << pct << "%)\n";
        out.flush();
      } else if (completedCells == 1 || completedCells == totalCells ||
                 completedCells % 25 == 0 ||
                 status == schemas::CellStatus::Failed) {
        out << runTag << "Cell " << completedCells << "/" << totalCells << " ("
            << std::fixed << std::setprecision(1) << pct << "%" << prunedSuffix
            << ", " << completedArticulations << "/" << totalArticulations
            << " articulations done) [" << cellId
            << "]: " << schemas::toString(status) << "\n";
        out.flush();
      }
    };

    out << runTag << "Starting measurement (" << totalArticulations
        << " articulation(s), " << totalCells << " cells) into "
        << runDir.getFullPathName().toStdString() << "...\n";
    out.flush();
    pipeline.runSynchronously();
    manager.unloadPlugin(restore.pluginId);
    if (args.sync) {
      const int updated = recomputeCellFeaturesForRun(
          *proj, runDir, /*force=*/true, newlyRecordedCellIds);
      out << "[sync] Recomputed features for " << updated
          << " kept cell(s) (skipped " << newlyRecordedCellIds.size()
          << " newly recorded cell(s)).\n";
      out.flush();
    }
  } catch (const std::exception &e) {
    manager.unloadPlugin(restore.pluginId);
    const std::string msg = std::string("Measurement failed: ") + e.what();
    err << "[run-one] Error: " << msg << "\n";
    writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
    return 1;
  }

  // Analyze, generate HTML report, and emit summary.yaml + latest_summary.yaml.
  try {
    if (!velocityZoneProfiles.empty())
      measure::saveVelocityZonesFile(runDir.getChildFile("velocity_zones.yaml"),
                                     velocityZoneProfiles);
    if (!cc1ZoneProfiles.empty())
      measure::saveCc1ZonesFile(runDir.getChildFile("cc1_zones.yaml"),
                                cc1ZoneProfiles);

    const auto reportFile = runDir.getChildFile("report.html");
    const auto htmlRes = analysis::writeHtmlReport(*proj, runDir, reportFile);
    if (!htmlRes.ok)
      out << "[run-one] Warning: HTML report generation failed: "
          << htmlRes.errorMessage.toStdString() << "\n";

    const auto summary = analyzeAndSummarizeRun(
        *proj, runDir, batchInst, elapsedSec(), reportFile, pluginName);

    schemas::saveInstrumentSummary(runDir.getChildFile("summary.yaml"),
                                   summary);
    schemas::saveInstrumentSummary(
        proj->root().getChildFile("latest_summary.yaml"), summary);

    proj->data().lastRunDir =
        runDir.getRelativePathFrom(proj->root()).toStdString();
    if (htmlRes.ok)
      proj->data().lastReport =
          reportFile.getRelativePathFrom(proj->root()).toStdString();
    project::ProjectIO::save(*proj);

    const std::string doneTag =
        (batchInst != nullptr && !batchInst->instrument.empty())
            ? ("[run-one: " + batchInst->instrument + "] ")
            : (!proj->data().name.empty()
                   ? ("[run-one: " + proj->data().name + "] ")
                   : "[run-one] ");
    out << doneTag << "Done in " << std::fixed << std::setprecision(1)
        << summary.durationSec << "s (" << summary.articulations.size()
        << " articulation(s) summarized).\n";
    return 0;
  } catch (const std::exception &e) {
    const std::string msg = std::string("Analysis failed: ") + e.what();
    err << "[run-one] Error: " << msg << "\n";
    writeFailureSummary(projectDir, batchInst, elapsedSec(), msg);
    return 1;
  }
}

int runBatch(const CliArgs &args, std::ostream &out, std::ostream &err) {
  const auto planFile = resolveRelativePath(
      args.planPath, juce::File::getCurrentWorkingDirectory());
  schemas::BatchPlan plan;
  try {
    plan = schemas::loadBatchPlan(planFile);
  } catch (const std::exception &e) {
    err << "[run-batch] Failed to load batch plan: " << e.what() << "\n";
    return 1;
  }

  const auto val = schemas::validateBatchPlan(plan);
  if (!val.ok) {
    for (const auto &e : val.errors)
      err << "[run-batch] Plan validation error: " << e << "\n";
    return 1;
  }

  const std::set<std::string> onlySet(args.onlyIds.begin(), args.onlyIds.end());

  const juce::String cliBin =
      args.cliBin.empty()
          ? juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                .getFullPathName()
          : juce::String(args.cliBin);

  const double timeoutSec = args.timeoutSec.has_value()
                                ? *args.timeoutSec
                                : static_cast<double>(args.timeoutMin.value_or(
                                      plan.defaultTimeoutMin)) *
                                      60.0;
  const int timeoutMs =
      std::max(100, static_cast<int>(std::lround(timeoutSec * 1000.0)));

  struct BatchFailure {
    std::string id;
    std::string instrument;
    std::string error;
    double durationSec{0.0};
    bool timedOut{false};
  };

  int ranDone = 0;
  int ranFailed = 0;
  int skippedDone = 0;
  int skippedOther = 0;
  int needsPrep = 0;
  std::vector<BatchFailure> failures;

  auto isRunnable = [&](const schemas::BatchInstrument &inst) -> bool {
    if (!onlySet.empty() && onlySet.count(inst.id) == 0)
      return false;
    if (inst.status == schemas::BatchItemStatus::Done && !args.force)
      return false;
    if (inst.status == schemas::BatchItemStatus::NeedsPrep ||
        inst.loader == schemas::BatchLoaderType::NeedsManualPrep)
      return false;
    if (inst.status == schemas::BatchItemStatus::Skipped)
      return false;
    if (inst.status == schemas::BatchItemStatus::Failed && !args.retryFailed &&
        !args.force)
      return false;
    if (inst.priority > args.maxPriority)
      return false;
    return true;
  };

  int totalToRun = 0;
  for (const auto &inst : plan.instruments)
    if (isRunnable(inst))
      ++totalToRun;

  int currentIdx = 0;

  for (auto &inst : plan.instruments) {
    if (!onlySet.empty() && onlySet.count(inst.id) == 0)
      continue;

    if (inst.status == schemas::BatchItemStatus::Done && !args.force) {
      ++skippedDone;
      continue;
    }
    if (inst.status == schemas::BatchItemStatus::NeedsPrep ||
        inst.loader == schemas::BatchLoaderType::NeedsManualPrep) {
      ++needsPrep;
      continue;
    }
    if (inst.status == schemas::BatchItemStatus::Skipped) {
      ++skippedOther;
      continue;
    }
    if (inst.status == schemas::BatchItemStatus::Failed && !args.retryFailed &&
        !args.force) {
      ++skippedOther;
      continue;
    }
    if (inst.priority > args.maxPriority) {
      ++skippedOther;
      continue;
    }

    ++currentIdx;
    const auto projDir = resolveProjectDir(plan, inst, planFile);
    if (args.dryRun) {
      out << "[run-batch] [" << currentIdx << "/" << totalToRun
          << "] DRY RUN: would run '" << inst.id << "' (P" << inst.priority
          << ", loader=" << schemas::toString(inst.loader) << ") -> "
          << projDir.getFullPathName().toStdString() << "\n";
      ++ranDone;
      continue;
    }

    out << "[run-batch] [" << currentIdx << "/" << totalToRun << "] Starting '"
        << inst.id << "' (P" << inst.priority << ") -> "
        << projDir.getFullPathName().toStdString() << "\n";

    inst.status = schemas::BatchItemStatus::Running;
    inst.lastError.clear();
    inst.lastUpdatedUtc = nowUtcIso();
    schemas::saveBatchPlan(planFile, plan);

    // Remove any stale latest_summary.yaml from an earlier attempt so a
    // crash or early failure cannot inherit outdated metadata.
    const auto latestSummary = projDir.getChildFile("latest_summary.yaml");
    if (latestSummary.existsAsFile())
      latestSummary.deleteFile();

    juce::StringArray cmd;
    cmd.add(cliBin);
    cmd.add("run-one");
    cmd.add(projDir.getFullPathName());
    cmd.add("--plan");
    cmd.add(planFile.getFullPathName());
    cmd.add("--id");
    cmd.add(juce::String(inst.id));
    if (args.noProbe)
      cmd.add("--no-probe");

    const auto itemStart = std::chrono::steady_clock::now();
    out.flush();
    const auto subRes = runSubprocessWithWatchdog(cmd, timeoutMs, &out);
    const double durSec = std::chrono::duration<double>(
                              std::chrono::steady_clock::now() - itemStart)
                              .count();
    inst.lastDurationSec = durSec;
    inst.lastUpdatedUtc = nowUtcIso();

    if (!subRes.started) {
      inst.status = schemas::BatchItemStatus::Failed;
      inst.lastError = "Failed to spawn child process: " + cliBin.toStdString();
      schemas::saveBatchPlan(planFile, plan);
      err << "[run-batch] Failed to start child for '" << inst.id << "'.\n";
      failures.push_back(
          {inst.id, inst.instrument, inst.lastError, durSec, false});
      ++ranFailed;
      continue;
    }

    if (subRes.timedOut) {
      inst.status = schemas::BatchItemStatus::Failed;
      if (args.timeoutSec.has_value()) {
        std::ostringstream oss;
        oss << "Timed out after " << std::fixed << std::setprecision(1)
            << *args.timeoutSec << " seconds";
        inst.lastError = oss.str();
      } else {
        const int mins = args.timeoutMin.value_or(plan.defaultTimeoutMin);
        inst.lastError = "Timed out after " + std::to_string(mins) + " minutes";
      }
      schemas::saveBatchPlan(planFile, plan);
      err << "[run-batch] '" << inst.id << "': " << inst.lastError << "\n";
      failures.push_back(
          {inst.id, inst.instrument, inst.lastError, durSec, true});
      ++ranFailed;
      continue;
    }

    if (!subRes.signaled && subRes.exitCode == 0) {
      inst.status = schemas::BatchItemStatus::Done;
      inst.lastError.clear();

      if (latestSummary.existsAsFile()) {
        try {
          const auto sum = schemas::loadInstrumentSummary(latestSummary);
          if (!sum.runDir.empty()) {
            const auto runFile = resolveRelativePath(sum.runDir, projDir);
            inst.lastRunDir = runFile.isAChildOf(projDir)
                                  ? runFile.getRelativePathFrom(projDir)
                                        .replaceCharacter('\\', '/')
                                        .toStdString()
                                  : sum.runDir;
          }
        } catch (...) {
          // Non-fatal: summary metadata is optional
        }
      }

      schemas::saveBatchPlan(planFile, plan);
      ++ranDone;
      out << "[run-batch] [" << currentIdx << "/" << totalToRun
          << "] Completed '" << inst.id << "' in " << std::fixed
          << std::setprecision(1) << durSec << "s (" << ranDone << " done, "
          << ranFailed << " failed, " << (totalToRun - currentIdx)
          << " remaining).\n";
      out.flush();
    } else {
      inst.status = schemas::BatchItemStatus::Failed;
      if (subRes.signaled) {
#if !JUCE_WINDOWS
        const char *sigName = ::strsignal(subRes.signalNum);
        inst.lastError = "Child process crashed (signal " +
                         std::to_string(subRes.signalNum) +
                         (sigName != nullptr ? (std::string(": ") + sigName)
                                             : std::string()) +
                         ")";
#else
        inst.lastError = "Child process crashed (signal " +
                         std::to_string(subRes.signalNum) + ")";
#endif
      } else {
        inst.lastError =
            "Child process exited with code " + std::to_string(subRes.exitCode);
      }

      if (latestSummary.existsAsFile()) {
        try {
          const auto sum = schemas::loadInstrumentSummary(latestSummary);
          if (!sum.error.empty())
            inst.lastError = sum.error;
        } catch (...) {
          // Keep exit-code / signal error message
        }
      }

      schemas::saveBatchPlan(planFile, plan);
      failures.push_back(
          {inst.id, inst.instrument, inst.lastError, durSec, false});
      ++ranFailed;
      err << "[run-batch] [" << currentIdx << "/" << totalToRun << "] Failed '"
          << inst.id << "': " << inst.lastError << " (" << ranDone << " done, "
          << ranFailed << " failed, " << (totalToRun - currentIdx)
          << " remaining).\n";
    }

    // Regenerate master_report.html incrementally after each instrument so the
    // user can inspect completed results while the rest of the batch runs.
    if (!args.dryRun) {
      try {
        const auto reportOut =
            planFile.getParentDirectory().getChildFile("master_report.html");
        const auto reportData =
            analysis::loadMasterReportFromBatchPlan(planFile);
        const auto reportRes =
            analysis::writeMasterReport(reportData, reportOut);
        if (!reportRes.ok) {
          err << "[run-batch] Warning: failed to update master_report.html: "
              << reportRes.errorMessage.toStdString() << "\n";
        }
      } catch (const std::exception &e) {
        err << "[run-batch] Warning: failed to update master_report.html: "
            << e.what() << "\n";
      }
    }
  }

  out << "\nBatch Summary:\n"
      << "  done (this run): " << ranDone << "\n"
      << "  failed:          " << ranFailed << "\n"
      << "  already done:    " << skippedDone << "\n"
      << "  needs_prep:      " << needsPrep << "\n"
      << "  skipped:         " << skippedOther << "\n";

  if (!args.dryRun) {
    try {
      const auto reportOut =
          planFile.getParentDirectory().getChildFile("master_report.html");
      const auto reportData = analysis::loadMasterReportFromBatchPlan(planFile);
      const auto reportRes = analysis::writeMasterReport(reportData, reportOut);
      if (reportRes.ok) {
        out << "  master report:   "
            << reportOut.getFullPathName().toStdString() << "\n"
            << "  needs attention: " << reportData.flaggedInstruments
            << " instrument(s), " << reportData.flaggedArticulations
            << " articulation(s)\n";
      } else {
        err << "[run-batch] Warning: failed to write master_report.html: "
            << reportRes.errorMessage.toStdString() << "\n";
      }
    } catch (const std::exception &e) {
      err << "[run-batch] Warning: failed to generate master_report.html: "
          << e.what() << "\n";
    }
  }

  if (!failures.empty()) {
    out << "\nFailures:\n";
    for (const auto &f : failures) {
      out << "  - " << f.id;
      if (!f.instrument.empty() && f.instrument != f.id)
        out << " (" << f.instrument << ")";
      out << " [" << std::fixed << std::setprecision(1) << f.durationSec
          << "s]: " << f.error << "\n";
      if (f.timedOut) {
        out << "      Hint: increase --timeout-min or switch this instrument "
               "to a lighter "
               "sampling_profile (e.g. balanced) in "
            << planFile.getFileName().toStdString() << "\n";
      }
    }
    out << "  Re-run failed instrument(s) with: --retry-failed\n";
  }

  return ranFailed == 0 ? 0 : 1;
}

int runReport(const CliArgs &args, std::ostream &out, std::ostream &err) {
  const auto cwd = juce::File::getCurrentWorkingDirectory();
  const auto planFile = resolveRelativePath(args.planPath, cwd);
  const auto outFile =
      args.outPath.empty()
          ? planFile.getParentDirectory().getChildFile("master_report.html")
          : resolveRelativePath(args.outPath, cwd);

  analysis::MasterReportData data;
  try {
    data = analysis::loadMasterReportFromBatchPlan(planFile);
  } catch (const std::exception &e) {
    err << "[report] Failed to load batch plan: " << e.what() << "\n";
    return 1;
  }

  // Backfill detailed per-instrument report.html for any completed run that
  // doesn't have one yet (e.g. runs executed from an older GUI Batch Queue).
  for (auto &inst : data.instruments) {
    if (inst.projectDir.empty() || inst.runDir.empty())
      continue;
    if (!inst.reportHtmlPath.empty() &&
        juce::File(juce::String(inst.reportHtmlPath)).existsAsFile())
      continue;

    const juce::File projDir(juce::String(inst.projectDir));
    const juce::File runDir(juce::String(inst.runDir));
    if (!projDir.getChildFile("project.yaml").existsAsFile() ||
        !runDir.getChildFile("manifest.yaml").existsAsFile()) {
      continue;
    }

    const auto reportHtml = runDir.getChildFile("report.html");
    try {
      const auto proj = project::ProjectIO::load(projDir);
      const auto hr = analysis::writeHtmlReport(proj, runDir, reportHtml);
      if (hr.ok && reportHtml.existsAsFile()) {
        inst.reportHtmlPath = reportHtml.getFullPathName().toStdString();
        out << "[report] Generated missing detailed report: "
            << inst.reportHtmlPath << "\n";

        const auto latestFile = projDir.getChildFile("latest_summary.yaml");
        if (latestFile.existsAsFile()) {
          auto sum = schemas::loadInstrumentSummary(latestFile);
          sum.reportHtml = inst.reportHtmlPath;
          schemas::saveInstrumentSummary(latestFile, sum);
        }
      }
    } catch (...) {
      // Non-fatal: continue generating master report.
    }
  }

  const auto res = analysis::writeMasterReport(data, outFile);
  if (!res.ok) {
    err << "[report] Failed to write master report: "
        << res.errorMessage.toStdString() << "\n";
    return 1;
  }

  out << "[report] Wrote master report: "
      << outFile.getFullPathName().toStdString() << "\n"
      << "  instruments:     " << data.totalInstruments << " ("
      << data.doneCount << " done, " << data.failedCount << " failed, "
      << data.needsPrepCount << " needs_prep)\n"
      << "  articulations:   " << data.totalArticulations << "\n"
      << "  needs attention: " << data.flaggedInstruments << " instrument(s), "
      << data.flaggedArticulations << " articulation(s)\n";
  return 0;
}

int runReanalyze(const CliArgs &args, std::ostream &out, std::ostream &err) {
  const auto planFile = resolveRelativePath(
      args.planPath, juce::File::getCurrentWorkingDirectory());
  if (!planFile.existsAsFile()) {
    err << "[reanalyze] Batch plan not found: "
        << planFile.getFullPathName().toStdString() << "\n";
    return 1;
  }

  schemas::BatchPlan plan;
  try {
    plan = schemas::loadBatchPlan(planFile);
  } catch (const std::exception &e) {
    err << "[reanalyze] Failed to parse batch plan: " << e.what() << "\n";
    return 1;
  }

  const std::set<std::string> onlySet(args.onlyIds.begin(), args.onlyIds.end());

  int totalUpdatedCells = 0;
  int totalReanalyzed = 0;

  for (const auto &inst : plan.instruments) {
    if (!onlySet.empty() && onlySet.count(inst.id) == 0)
      continue;

    const auto projDir = resolveProjectDir(plan, inst, planFile);
    if (!projDir.getChildFile("project.yaml").existsAsFile())
      continue;

    std::optional<project::Project> projOpt;
    try {
      projOpt = project::ProjectIO::load(projDir);
    } catch (const std::exception &e) {
      err << "[reanalyze] Skipping '" << inst.id << "': " << e.what() << "\n";
      continue;
    }
    auto &proj = *projOpt;

    const auto runDir = proj.lastRunDir();
    const auto manifestFile = runDir.getChildFile("manifest.yaml");
    if (!runDir.isDirectory() || !manifestFile.existsAsFile())
      continue;

    const int updated =
        recomputeCellFeaturesForRun(proj, runDir, args.force, {});

    double prevDuration = 0.0;
    std::string prevPluginName = inst.pluginName;
    const auto latestSummaryFile = projDir.getChildFile("latest_summary.yaml");
    if (latestSummaryFile.existsAsFile()) {
      try {
        const auto prev = schemas::loadInstrumentSummary(latestSummaryFile);
        prevDuration = prev.durationSec;
        if (!prev.pluginName.empty())
          prevPluginName = prev.pluginName;
      } catch (...) {
      }
    }

    const auto reportHtml = runDir.getChildFile("report.html");
    try {
      const auto summary = analyzeAndSummarizeRun(
          proj, runDir, &inst, prevDuration, reportHtml, prevPluginName);
      schemas::saveInstrumentSummary(latestSummaryFile, summary);
      (void)analysis::writeHtmlReport(proj, runDir, reportHtml);
      totalUpdatedCells += updated;
      ++totalReanalyzed;
      out << "[reanalyze] " << inst.id << ": recomputed " << updated
          << " cell(s), regenerated report & summary.\n";
    } catch (const std::exception &e) {
      err << "[reanalyze] Failed for '" << inst.id << "': " << e.what() << "\n";
    }
  }

  out << "[reanalyze] Done: " << totalReanalyzed << " instrument(s), "
      << totalUpdatedCells << " cell(s) recomputed.\n";
  return runReport(args, out, err);
}

int runSync(const CliArgs &args, std::ostream &out, std::ostream &err) {
  const auto planFile = resolveRelativePath(
      args.planPath, juce::File::getCurrentWorkingDirectory());
  if (!planFile.existsAsFile()) {
    err << "[sync] Batch plan not found: "
        << planFile.getFullPathName().toStdString() << "\n";
    return 1;
  }

  schemas::BatchPlan plan;
  try {
    plan = schemas::loadBatchPlan(planFile);
  } catch (const std::exception &e) {
    err << "[sync] Failed to parse batch plan: " << e.what() << "\n";
    return 1;
  }

  const auto cliBin =
      args.cliBin.empty()
          ? juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                .getFullPathName()
          : juce::String(args.cliBin);

  const std::set<std::string> onlySet(args.onlyIds.begin(), args.onlyIds.end());

  std::vector<std::size_t> indices;
  int skippedNoRun = 0;
  for (std::size_t i = 0; i < plan.instruments.size(); ++i) {
    const auto &inst = plan.instruments[i];
    if (!onlySet.empty() && onlySet.count(inst.id) == 0)
      continue;
    const auto projDir = resolveProjectDir(plan, inst, planFile);
    if (!projDir.getChildFile("project.yaml").existsAsFile()) {
      ++skippedNoRun;
      continue;
    }
    try {
      const auto proj = project::ProjectIO::load(projDir);
      const auto runDir = proj.lastRunDir();
      if (!runDir.isDirectory() ||
          !runDir.getChildFile("manifest.yaml").existsAsFile()) {
        ++skippedNoRun;
        continue;
      }
    } catch (...) {
      ++skippedNoRun;
      continue;
    }
    indices.push_back(i);
  }

  const int totalToSync = static_cast<int>(indices.size());
  out << "[sync] Plan '" << plan.name << "': " << totalToSync
      << " instrument(s) with existing runs to sync"
      << (skippedNoRun > 0
              ? (" (" + std::to_string(skippedNoRun) + " without runs skipped)")
              : std::string())
      << (args.dryRun ? " [DRY-RUN]" : "") << ".\n";
  out.flush();

  int syncedOk = 0;
  int syncedFailed = 0;
  int currentIdx = 0;

  for (const auto idx : indices) {
    ++currentIdx;
    auto &inst = plan.instruments[idx];
    const auto projDir = resolveProjectDir(plan, inst, planFile);

    if (args.dryRun) {
      CliArgs oneArgs;
      oneArgs.command = CliCommand::RunOne;
      oneArgs.projectDir = projDir.getFullPathName().toStdString();
      oneArgs.planPath = planFile.getFullPathName().toStdString();
      oneArgs.instrumentId = inst.id;
      oneArgs.sync = true;
      oneArgs.dryRun = true;
      oneArgs.reprobe = args.reprobe;
      oneArgs.noProbe = args.noProbe;
      if (runOne(oneArgs, out, err) == 0)
        ++syncedOk;
      else
        ++syncedFailed;
      continue;
    }

    const int timeoutMs =
        args.timeoutSec.has_value()
            ? std::max(100, static_cast<int>(std::lround(*args.timeoutSec * 1000.0)))
            : std::max(1, args.timeoutMin.value_or(plan.defaultTimeoutMin)) *
                  60 * 1000;

    out << "[sync] [" << currentIdx << "/" << totalToSync << "] Syncing '"
        << inst.id << "' -> " << projDir.getFullPathName().toStdString()
        << "\n";
    out.flush();

    juce::StringArray cmd;
    cmd.add(cliBin);
    cmd.add("run-one");
    cmd.add(projDir.getFullPathName());
    cmd.add("--sync");
    cmd.add("--plan");
    cmd.add(planFile.getFullPathName());
    cmd.add("--id");
    cmd.add(juce::String(inst.id));
    if (args.reprobe)
      cmd.add("--reprobe");
    if (args.noProbe)
      cmd.add("--no-probe");

    const auto itemStart = std::chrono::steady_clock::now();
    const auto subRes = runSubprocessWithWatchdog(cmd, timeoutMs, &out);
    const double durSec = std::chrono::duration<double>(
                              std::chrono::steady_clock::now() - itemStart)
                              .count();

    if (subRes.started && !subRes.timedOut && !subRes.signaled &&
        subRes.exitCode == 0) {
      ++syncedOk;
      out << "[sync] [" << currentIdx << "/" << totalToSync << "] Synced '"
          << inst.id << "' in " << std::fixed << std::setprecision(1) << durSec
          << "s (" << syncedOk << " ok, " << syncedFailed << " failed).\n";
      out.flush();
    } else {
      ++syncedFailed;
      std::string failReason;
      if (subRes.timedOut) {
        if (args.timeoutSec.has_value()) {
          std::ostringstream oss;
          oss << std::fixed << std::setprecision(1) << *args.timeoutSec;
          failReason = " (timed out after " + oss.str() + "s)";
        } else {
          const int mins =
              std::max(1, args.timeoutMin.value_or(plan.defaultTimeoutMin));
          failReason = " (timed out after " + std::to_string(mins) + " min)";
        }
      } else if (subRes.signaled) {
        failReason = " (signal " + std::to_string(subRes.signalNum) + ")";
      } else {
        failReason = " (exit " + std::to_string(subRes.exitCode) + ")";
      }
      err << "[sync] [" << currentIdx << "/" << totalToSync << "] Failed '"
          << inst.id << "'" << failReason << ".\n";
    }

    try {
      const auto reportOut =
          planFile.getParentDirectory().getChildFile("master_report.html");
      const auto reportData = analysis::loadMasterReportFromBatchPlan(planFile);
      (void)analysis::writeMasterReport(reportData, reportOut);
    } catch (...) {
    }
  }

  out << "\nSync Summary:\n"
      << "  synced:       " << syncedOk << "\n"
      << "  failed:       " << syncedFailed << "\n"
      << "  no run yet:   " << skippedNoRun << "\n";

  if (!args.dryRun) {
    try {
      const auto reportOut =
          planFile.getParentDirectory().getChildFile("master_report.html");
      const auto reportData = analysis::loadMasterReportFromBatchPlan(planFile);
      if (analysis::writeMasterReport(reportData, reportOut).ok) {
        out << "  master report: "
            << reportOut.getFullPathName().toStdString() << "\n";
      }
    } catch (...) {
    }
  }

  return syncedFailed > 0 ? 1 : 0;
}

int runSuggest(const CliArgs &args, std::ostream &out, std::ostream &err) {
  const auto planFile = resolveRelativePath(
      args.planPath, juce::File::getCurrentWorkingDirectory());
  if (!planFile.existsAsFile()) {
    err << "[suggest] Batch plan not found: "
        << planFile.getFullPathName().toStdString() << "\n";
    return 1;
  }

  schemas::BatchPlan plan;
  try {
    plan = schemas::loadBatchPlan(planFile);
  } catch (const std::exception &e) {
    err << "[suggest] Failed to parse batch plan: " << e.what() << "\n";
    return 1;
  }

  const std::set<std::string> onlySet(args.onlyIds.begin(), args.onlyIds.end());
  int totalSuggestions = 0;
  int appliedCount = 0;

  for (const auto &inst : plan.instruments) {
    if (!onlySet.empty() && onlySet.count(inst.id) == 0)
      continue;

    const auto projDir = resolveProjectDir(plan, inst, planFile);
    const auto latestFile = projDir.getChildFile("latest_summary.yaml");
    if (!latestFile.existsAsFile())
      continue;

    schemas::InstrumentSummary sum;
    try {
      sum = schemas::loadInstrumentSummary(latestFile);
    } catch (const std::exception &e) {
      err << "[suggest] Failed to read summary for '" << inst.id
          << "': " << e.what() << "\n";
      continue;
    }

    bool printedInstHeader = false;
    std::unordered_map<std::string, juce::File> artFileByKey;
    if (args.applySafe && projDir.getChildFile("project.yaml").existsAsFile()) {
      try {
        auto proj = project::ProjectIO::load(projDir);
        for (const auto &f : proj.articulationFiles()) {
          try {
            auto art = io::YamlIO::load(f).as<schemas::Articulation>();
            if (art.name.empty())
              art.name = f.getFileNameWithoutExtension().toStdString();
            artFileByKey[measure::sanitiseArticulationKey(art.name)] = f;
          } catch (...) {
          }
        }
      } catch (...) {
      }
    }

    for (const auto &art : sum.articulations) {
      if (art.suggestions.empty())
        continue;

      if (!printedInstHeader) {
        out << "\n=== " << (inst.library.empty() ? "" : (inst.library + " — "))
            << (inst.instrument.empty() ? inst.id : inst.instrument) << " ("
            << inst.id << ") ===\n";
        printedInstHeader = true;
      }

      const std::string rowLabel =
          art.typeLabel.empty()
              ? art.name
              : (art.name + " [" + art.typeLabel + "]");
      out << "  " << rowLabel << ":\n";

      for (const auto &sg : art.suggestions) {
        ++totalSuggestions;
        out << "    [" << sg.severity << "/" << sg.confidence
            << (sg.autoApplicable ? "/auto" : "") << "] " << sg.id << ": "
            << sg.title << "\n";
        if (!sg.detail.empty())
          out << "      " << sg.detail << "\n";

        if (args.applySafe && sg.autoApplicable) {
          if (const auto actIt = sg.action.find("set.repetitions");
              actIt != sg.action.end()) {
            int newReps = 0;
            if (!parseIntStrict(actIt->second, newReps) || newReps < 1)
              continue;

            const auto artKey = measure::sanitiseArticulationKey(art.name);
            const auto fIt = artFileByKey.find(artKey);
            if (fIt == artFileByKey.end() || !fIt->second.existsAsFile()) {
              err << "      [apply-safe] Articulation YAML not found for '"
                  << art.name << "'\n";
              continue;
            }

            std::string oldValStr = "<default>";
            try {
              const auto prevNode = io::YamlIO::load(fIt->second);
              if (prevNode["repetitions"] && !prevNode["repetitions"].IsNull())
                oldValStr =
                    std::to_string(prevNode["repetitions"].as<int>());
            } catch (...) {
            }

            try {
              io::YamlIO::mutate(fIt->second, [&](YAML::Node &root) {
                root["repetitions"] = newReps;
              });
              ++appliedCount;
              out << "      [applied] "
                  << fIt->second.getFileName().toStdString()
                  << ": repetitions " << oldValStr << " -> " << newReps
                  << "\n";
            } catch (const std::exception &e) {
              err << "      [apply-safe] Failed to update '"
                  << fIt->second.getFullPathName().toStdString()
                  << "': " << e.what() << "\n";
            }
          }
        }
      }
    }
  }

  out << "\n[suggest] Total: " << totalSuggestions << " suggestion(s)";
  if (args.applySafe)
    out << ", applied " << appliedCount << " safe change(s)";
  out << ".\n";
  return 0;
}

int runProbeVelocity(const CliArgs &args, std::ostream &out,
                     std::ostream &err) {
  const auto projDir = resolveRelativePath(
      args.projectDir, juce::File::getCurrentWorkingDirectory());
  if (!projDir.getChildFile("project.yaml").existsAsFile()) {
    err << "[probe-velocity] project.yaml not found in "
        << projDir.getFullPathName().toStdString() << "\n";
    return 1;
  }

  auto proj = project::ProjectIO::load(projDir);
  proj.refresh();

  hosting::HostedPluginManager manager;
  manager.prepareToPlay(48'000.0, 512);

  const auto restore = project::PluginLoader::restorePluginAndPatch(
      proj, manager, /*allowBatchPlanFallback*/ true);
  if (!restore.pluginLoaded) {
    err << "[probe-velocity] Failed to restore plugin: "
        << restore.errorMessage.toStdString() << "\n";
    return 1;
  }
  measure::OfflineRenderer::pumpMessageLoopIfOnMessageThread(
      kPluginStateSettleMs);

  std::vector<std::pair<juce::File, schemas::Articulation>> loadedArts;
  std::set<int> keyswitchNotes;
  for (const auto &f : proj.articulationFiles()) {
    auto art = io::YamlIO::load(f).as<schemas::Articulation>();
    if (art.name.empty())
      art.name = f.getFileNameWithoutExtension().toStdString();
    for (const auto &ev : art.prefix.events)
      if (const auto *ne = std::get_if<schemas::NoteEvent>(&ev);
          ne != nullptr && ne->note >= 0 && ne->note <= 127)
        keyswitchNotes.insert(ne->note);
    loadedArts.emplace_back(f, std::move(art));
  }

  waitForSamplePreloadSettle(manager, restore.pluginId,
                             restore.description.name.toStdString(), loadedArts,
                             keyswitchNotes, 48'000, 512, out);

  auto matchesOnly = [&](const std::string &name) -> bool {
    if (args.onlyIds.empty())
      return true;
    for (const auto &pat : args.onlyIds)
      if (juce::String(name).equalsIgnoreCase(juce::String(pat)))
        return true;
    return false;
  };

  for (const auto &[f, art] : loadedArts) {
    if (!matchesOnly(art.name))
      continue;

    measure::VelocityZoneProber::AdaptiveOptions aopts;
    aopts.sampleRate = 48'000;
    aopts.blockSize = 512;
    aopts.roundRobinCount =
        art.roundRobin.has_value() ? art.roundRobin->count : 0;
    aopts.minStepMs = 15.0;
    aopts.minPeakDbfs = -62.0;
    aopts.refineBoundaries = true;
    aopts.forceFullSweep = args.force;
    aopts.excludedNotes = keyswitchNotes;

    const auto res = measure::VelocityZoneProber::probeAdaptive(
        manager, restore.pluginId, art, aopts);

    const char *kindStr = "Flat";
    if (res.model.kind == measure::VelocityZoneProber::VelocityModelKind::Zones)
      kindStr = "Zones";
    else if (res.model.kind ==
             measure::VelocityZoneProber::VelocityModelKind::LinearRamp)
      kindStr = "LinearRamp";

    out << "\n=== " << proj.data().name << " / " << art.name << " ("
        << schemas::toString(art.type) << ", RR=" << aopts.roundRobinCount
        << ") ===\n";
    out << "  Stage 0 gate: " << (res.gatePassed ? "PASS" : "REJECT") << " ("
        << res.gateReason << ")"
        << " | pitches=" << res.gatePitchesProbed
        << " x reps=" << res.gateRepsPerVel << " | medDelta=" << std::fixed
        << std::setprecision(1) << res.gateMedianDeltaMs << " ms"
        << " | signCons=" << std::setprecision(0)
        << (res.gateSignConsistency * 100.0) << "%"
        << " | minPeak=" << std::setprecision(1) << res.gateMinPeakDbfs
        << " dBFS\n";
    if (!res.sweepPoints.empty()) {
      out << "  Stage 1 sweep (pitches:";
      for (const int p : res.sweepPitches)
        out << " " << p;
      out << "):\n    ";
      for (const auto &pt : res.sweepPoints) {
        if (pt.valid)
          out << "v" << pt.velocity << ":" << std::setprecision(1) << pt.delayMs
              << " ";
        else
          out << "v" << pt.velocity << ":--- ";
      }
      out << "\n";
      out << "  Stage 2 model: " << kindStr << " | R2=" << std::setprecision(2)
          << res.model.rSquared << " | RMSE(flat=" << std::setprecision(1)
          << res.model.flatRmseMs << ", lin=" << res.model.linearRmseMs
          << ", s2=" << res.model.step2RmseMs
          << ", s3=" << res.model.step3RmseMs << ")"
          << " | BIC(flat=" << res.model.flatBic
          << ", lin=" << res.model.linearBic << ", s2=" << res.model.step2Bic
          << ", s3=" << res.model.step3Bic << ")\n";
      if (res.model.kind ==
          measure::VelocityZoneProber::VelocityModelKind::Zones) {
        out << "  Zones:";
        for (const auto &z : res.model.zones)
          out << " [v" << z.minVelocity << "-" << z.maxVelocity << ": "
              << std::setprecision(1) << z.medianDelayMs << " ms]";
        out << "\n";
      } else if (res.model.kind ==
                 measure::VelocityZoneProber::VelocityModelKind::LinearRamp) {
        out << "  Ramp: slope=" << std::setprecision(3)
            << res.model.linearSlopeMsPerVel
            << " ms/vel, intercept=" << std::setprecision(1)
            << res.model.linearInterceptMs << " ms\n";
      }
    }
    out << "  Elapsed: " << std::setprecision(2) << res.elapsedSec << " s\n";
  }

  return 0;
}

int runCli(const std::vector<std::string> &args, std::ostream &out,
           std::ostream &err) {
  const auto parsed = parseCliArgs(args);
  switch (parsed.command) {
  case CliCommand::Help:
    printUsage(out);
    return 0;

  case CliCommand::Error:
    err << "Error: " << parsed.errorMessage << "\n\n";
    printUsage(err);
    return 1;

  case CliCommand::Validate:
    return runValidate(
        resolveRelativePath(parsed.planPath,
                            juce::File::getCurrentWorkingDirectory()),
        out, err);

  case CliCommand::RunOne:
    return runOne(parsed, out, err);

  case CliCommand::RunBatch:
    return runBatch(parsed, out, err);

  case CliCommand::Report:
    return runReport(parsed, out, err);

  case CliCommand::Reanalyze:
    return runReanalyze(parsed, out, err);

  case CliCommand::Sync:
    return runSync(parsed, out, err);

  case CliCommand::Suggest:
    return runSuggest(parsed, out, err);

  case CliCommand::ProbeVelocity:
    return runProbeVelocity(parsed, out, err);
  }
  return 1;
}

} // namespace vstdelayest::cli
