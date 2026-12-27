// SPDX-License-Identifier: GPL-3.0-or-later
// Ctrl+C at a password prompt gives the terminal its echo back; there and while --password-stdin
// waits for an empty pipe it ends the CLI with exit code 4. Runs the CLI on a terminal of its own.
// Arguments: the CLI, an archive whose names are encrypted, a directory that does not exist.
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace {
using namespace std::chrono_literals;

bool echoes(int terminal) {
    termios t{};
    return tcgetattr(terminal, &t) == 0 && (t.c_lflag & ECHO) != 0;
}

template <class Condition> bool soon(Condition condition) {
    for (int i = 0; i < 1200; ++i) { // a minute, for sanitizer builds
        if (condition()) {
            return true;
        }
        std::this_thread::sleep_for(50ms);
    }
    return false;
}

bool interrupted_prompt(std::vector<std::string> command) {
    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
        std::perror("terminal");
        if (master >= 0) {
            close(master);
        }
        return false;
    }
    const int terminal = open(ptsname(master), O_RDWR | O_NOCTTY);
    if (terminal < 0 || !echoes(terminal)) {
        std::perror("terminal");
        if (terminal >= 0) {
            close(terminal);
        }
        close(master);
        return false;
    }
    std::vector<char *> arguments;
    for (auto &a : command) {
        arguments.push_back(a.data());
    }
    arguments.push_back(nullptr);
    const pid_t child = fork();
    if (child < 0) {
        std::perror("fork");
        close(terminal);
        close(master);
        return false;
    }
    if (child == 0) {
        dup2(terminal, 0);
        dup2(terminal, 1);
        dup2(terminal, 2);
        close(master);
        if (terminal > 2) {
            close(terminal);
        }
        execv(arguments[0], arguments.data());
        _exit(127);
    }
    int status = 0;
    const bool asked = soon([&] { return !echoes(terminal); });
    kill(child, SIGINT);
    const bool ended = soon([&] { return waitpid(child, &status, WNOHANG) == child; });
    if (!ended) {
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
    }
    const bool restored = echoes(terminal);
    close(terminal);
    close(master);
    std::printf("%s: asked %d, ended %d, exited by itself %d, echo restored %d\n",
                command[1].c_str(), asked, ended, WIFEXITED(status), restored);
    return asked && ended && WIFEXITED(status) && WEXITSTATUS(status) == 4 && restored;
}

bool interrupted_stdin(std::vector<std::string> command) {
    std::vector<char *> arguments;
    for (auto &a : command) {
        arguments.push_back(a.data());
    }
    arguments.push_back(nullptr);
    // Until the CLI has blocked the signal it just ends by it; then it is tried again.
    for (auto wait = 1s; wait <= 16s; wait *= 2) {
        int ends[2];
        if (pipe(ends) != 0) {
            return false;
        }
        const pid_t child = fork();
        if (child < 0) {
            std::perror("fork");
            close(ends[0]);
            close(ends[1]);
            return false;
        }
        if (child == 0) {
            dup2(ends[0], 0);
            close(ends[0]);
            close(ends[1]);
            execv(arguments[0], arguments.data());
            _exit(127);
        }
        int status = 0;
        std::this_thread::sleep_for(wait);
        const bool waits = waitpid(child, &status, WNOHANG) == 0;
        bool ended = false;
        if (waits) {
            kill(child, SIGINT);
            ended = soon([&] { return waitpid(child, &status, WNOHANG) == child; });
            if (!ended) {
                kill(child, SIGKILL);
                waitpid(child, &status, 0);
            }
        }
        close(ends[0]);
        close(ends[1]);
        std::printf("%s from a pipe: waited %d, ended %d, status %d\n", command[1].c_str(), waits,
                    ended, status);
        if (!waits || !ended || WIFEXITED(status)) {
            return waits && ended && WEXITSTATUS(status) == 4;
        }
    }
    return false;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 4) {
        return 2;
    }
    const bool list = interrupted_prompt({argv[1], "list", argv[2]});
    const bool extract = interrupted_prompt({argv[1], "extract", argv[2], "-o", argv[3]});
    const bool piped = interrupted_stdin({argv[1], "list", argv[2], "--password-stdin"});
    const bool encrypts =
        interrupted_stdin({argv[1], "compress", argv[2], "-o", std::string{argv[3]} + ".zip",
                           "--encrypt", "--password-stdin"});
    return list && extract && piped && encrypts ? 0 : 1;
}
