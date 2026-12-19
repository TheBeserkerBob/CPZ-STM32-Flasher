#include "pty_process.h"

#if defined(_WIN32)

namespace platform {
PtyProcess::~PtyProcess() = default;
bool PtyProcess::start(const std::vector<std::string>&, int, int) { return false; }
long PtyProcess::read_some(char*, size_t) { return -1; }
bool PtyProcess::write_bytes(const char*, size_t) { return false; }
bool PtyProcess::poll_exit(int& exit_code) { exit_code = -1; return true; }
void PtyProcess::terminate() {}
bool PtyProcess::running() const { return false; }
void PtyProcess::close_master() {}
} // namespace platform

#else

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {

PtyProcess::~PtyProcess() {
    terminate();
    int ignored = 0;
    if (pid_ > 0 && !exited_) {
        // Give the child a moment to die, then force it.
        for (int i = 0; i < 20 && !poll_exit(ignored); ++i) {
            usleep(50 * 1000);
        }
        if (!exited_) {
            kill(pid_, SIGKILL);
            waitpid(pid_, nullptr, 0);
        }
    }
    close_master();
}

void PtyProcess::close_master() {
    if (master_fd_ >= 0) {
        close(master_fd_);
        master_fd_ = -1;
    }
}

bool PtyProcess::start(const std::vector<std::string>& argv, int cols, int rows) {
    if (argv.empty() || running()) {
        return false;
    }
    // A previous command has finished: release its terminal before starting a new one.
    close_master();
    pid_ = -1;
    exited_ = false;

    const int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (master < 0) {
        return false;
    }
    if (grantpt(master) != 0 || unlockpt(master) != 0) {
        close(master);
        return false;
    }
    char slave_name[128] = {};
    if (ptsname_r(master, slave_name, sizeof(slave_name)) != 0) {
        close(master);
        return false;
    }

    winsize size{};
    size.ws_col = static_cast<unsigned short>(cols);
    size.ws_row = static_cast<unsigned short>(rows);
    ioctl(master, TIOCSWINSZ, &size);

    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& arg : argv) {
        args.push_back(const_cast<char*>(arg.c_str()));
    }
    args.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        close(master);
        return false;
    }

    if (pid == 0) {
        setsid();
        const int slave = open(slave_name, O_RDWR);
        if (slave < 0) {
            _exit(126);
        }
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, STDIN_FILENO);
        dup2(slave, STDOUT_FILENO);
        dup2(slave, STDERR_FILENO);
        if (slave > STDERR_FILENO) {
            close(slave);
        }
        setenv("TERM", "xterm", 1);
        setenv("COLUMNS", std::to_string(cols).c_str(), 1);
        setenv("LINES", std::to_string(rows).c_str(), 1);
        execvp(args[0], args.data());
        _exit(127);
    }

    master_fd_ = master;
    pid_ = pid;
    exited_ = false;
    fcntl(master_fd_, F_SETFL, fcntl(master_fd_, F_GETFL, 0) | O_NONBLOCK);
    return true;
}

long PtyProcess::read_some(char* buffer, size_t capacity) {
    if (master_fd_ < 0) {
        return -1;
    }
    const ssize_t count = read(master_fd_, buffer, capacity);
    if (count > 0) {
        return static_cast<long>(count);
    }
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
        return 0;
    }
    return -1; // EOF or EIO: the child closed its side
}

bool PtyProcess::write_bytes(const char* data, size_t length) {
    if (master_fd_ < 0) {
        return false;
    }
    return write(master_fd_, data, length) == static_cast<ssize_t>(length);
}

bool PtyProcess::poll_exit(int& exit_code) {
    if (pid_ <= 0) {
        exit_code = -1;
        return true;
    }
    if (exited_) {
        return true;
    }
    int status = 0;
    const pid_t result = waitpid(pid_, &status, WNOHANG);
    if (result == 0) {
        return false;
    }
    exited_ = true;
    if (result < 0) {
        exit_code = -1;
    } else if (WIFEXITED(status)) {
        exit_code = WEXITSTATUS(status);
    } else {
        exit_code = -1;
    }
    return true;
}

void PtyProcess::terminate() {
    if (pid_ > 0 && !exited_) {
        kill(pid_, SIGTERM);
    }
}

bool PtyProcess::running() const {
    return pid_ > 0 && !exited_;
}

} // namespace platform

#endif
