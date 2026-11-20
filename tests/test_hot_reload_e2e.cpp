// E2E hot-reload: run the real daemon as a subprocess with NAME_MATCH set to a name that matches
// no device (so it never grabs anything or creates a virtual mouse), and drive config.ini through
// every reload outcome while watching its log — port of test_hot_reload_e2e.py.
#include "testutil.h"

#include <signal.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

#include <sstream>

using namespace veloscroll;
using vstest::DaemonTest;

namespace {

class DaemonProc {
public:
    DaemonProc(const std::string& cfgPath, const std::string& logPath) {
        cfg_ = cfgPath;
        log_ = logPath;
        ::setenv("VELOSCROLL_CONFIG", cfgPath.c_str(), 1);
        int logfd = ::open(logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        pid_ = ::fork();
        if (pid_ == 0) {
            ::dup2(logfd, STDOUT_FILENO);
            ::dup2(logfd, STDERR_FILENO);
            if (logfd > 2) ::close(logfd);
            ::execl(VELOSCROLL_DAEMON_PATH, "veloscroll", (char*)nullptr);
            _exit(1);
        }
        if (logfd > 0) ::close(logfd);
    }
    ~DaemonProc() { stop(); }
    void writeCfg(const std::string& text) {
        std::ofstream f(cfg_);
        f << text;
        f.close();
    }
    void removeCfg() { ::remove(cfg_.c_str()); }
    std::string readLog() {
        std::ifstream f(log_);
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }
    void waitFor(const std::string& needle, double timeout = 10.0) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeout);
        while (std::chrono::steady_clock::now() < deadline) {
            if (readLog().find(needle) != std::string::npos) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        FAIL() << needle << " not found within " << timeout << "s; log tail:\n" << readLog();
    }
    void assertNoReloadActivity(double seconds = 4.5) {
        size_t before = reloadLines(readLog()).size();
        std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
        size_t after = reloadLines(readLog()).size();
        EXPECT_EQ(after, before);  // two full scan cycles pass without any new reload line
    }
    void stop() {
        if (pid_ > 0) {
            ::kill(pid_, SIGTERM);
            int status = 0;
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline) {
                if (::waitpid(pid_, &status, WNOHANG) == pid_) { pid_ = -1; return; }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            ::kill(pid_, SIGKILL);
            ::waitpid(pid_, &status, 0);
            pid_ = -1;
        }
    }

private:
    static std::vector<std::string> reloadLines(const std::string& text) {
        std::vector<std::string> lines;
        const char* markers[] = {"config reloaded:", "config reload rejected", "config file missing"};
        std::istringstream ss(text);
        std::string line;
        while (std::getline(ss, line)) {
            for (auto* m : markers)
                if (line.find(m) != std::string::npos) { lines.push_back(line); break; }
        }
        return lines;
    }
    std::string cfg_, log_;
    pid_t pid_ = -1;
};

TEST_F(DaemonTest, hot_reload_lifecycle) {
    std::string cfg = "/tmp/veloscroll-e2e-cfg-" + std::to_string(::getpid()) + ".ini";
    std::string log = "/tmp/veloscroll-e2e-log-" + std::to_string(::getpid()) + ".log";
    ::remove(cfg.c_str());
    DaemonProc d(cfg, log);
    // Phase 1 — startup with one override.
    d.writeCfg("[veloscroll]\nNAME_MATCH = ZzNoSuchMouse\n");
    d.waitFor("config loaded from " + cfg + " (1 override(s))");

    // Phase 2 — live change applies within a couple of scan cycles.
    d.writeCfg("[veloscroll]\nNAME_MATCH = ZzNoSuchMouse\nCURVE = 0.6\n");
    d.waitFor("config reloaded: CURVE 0.5->0.6");

    // Phase 3 — malformed parse is rejected and NOT retried while the file stays put.
    d.writeCfg("[veloscroll]\nNAME_MATCH = ZzNoSuchMouse\nCURVE = abc\n");
    d.waitFor("config reload rejected, keeping current values:");
    EXPECT_NE(d.readLog().find("CURVE in " + cfg + ": expected a number (got 'abc')"), std::string::npos);
    d.assertNoReloadActivity();

    // Phase 4 — fixing the file re-triggers the check; the old value is still in effect.
    d.writeCfg("[veloscroll]\nNAME_MATCH = ZzNoSuchMouse\nCURVE = 0.7\n");
    d.waitFor("config reloaded: CURVE 0.6->0.7");

    // Phase 5 — deleting the file is noticed once; values are kept, no repeat notices.
    d.removeCfg();
    d.waitFor("config file missing — keeping current values");
    d.assertNoReloadActivity();

    // Phase 6 — recreating the file resumes normal reloads from the kept value.
    d.writeCfg("[veloscroll]\nNAME_MATCH = ZzNoSuchMouse\nCURVE = 0.8\n");
    d.waitFor("config reloaded: CURVE 0.7->0.8");

    std::string text = d.readLog();
    int missing = 0;
    {
        std::istringstream ss(text);
        std::string line;
        while (std::getline(ss, line))
            if (line.find("config file missing — keeping current values") != std::string::npos) missing++;
    }
    EXPECT_EQ(missing, 1);
    d.stop();
    ::remove(cfg.c_str());
    ::remove(log.c_str());
}

}  // namespace
