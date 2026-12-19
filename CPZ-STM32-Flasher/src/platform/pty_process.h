/*
 * Runs a command on a pseudo-terminal so interactive prompts (yes/no, etc.)
 * work exactly as they do in a normal terminal.
 */

#pragma once

#include <cstddef>
#include <string>
#include <sys/types.h>
#include <vector>

namespace platform {

class PtyProcess {
public:
    PtyProcess() = default;
    ~PtyProcess();

    PtyProcess(const PtyProcess&) = delete;
    PtyProcess& operator=(const PtyProcess&) = delete;

    bool start(const std::vector<std::string>& argv, int cols, int rows);

    // Non-blocking. Returns bytes read, 0 if nothing is available, -1 at end of output.
    long read_some(char* buffer, size_t capacity);
    bool write_bytes(const char* data, size_t length);

    // Non-blocking. True once the command has finished; exit_code is -1 if it was killed.
    bool poll_exit(int& exit_code);
    void terminate();

    bool running() const;

private:
    void close_master();

    int master_fd_ = -1;
    pid_t pid_ = -1;
    bool exited_ = false;
};

} // namespace platform
