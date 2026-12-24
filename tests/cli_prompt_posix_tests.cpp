// SPDX-License-Identifier: GPL-3.0-or-later
// Ctrl+C at a password prompt gives the terminal its echo back. Runs the CLI on a terminal of its
// own. Arguments: the CLI, an archive whose names are encrypted, a directory that does not exist.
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
        return false;
    }
    const int terminal = open(ptsname(master), O_RDWR | O_NOCTTY);
    if (terminal < 0 || !echoes(terminal)) {
        std::perror("terminal");
        return false;
    }
    std::vector<char *> arguments;
    for (auto &a : command) {
        arguments.push_back(a.data());
    }
    arguments.push_back(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        dup2(terminal, 0);
        dup2(terminal, 1);
        dup2(terminal, 2);
        execv(arguments[0], arguments.data());
        _exit(127);
    }
    int status = 0;
    const bool asked = child > 0 && soon([&] { return !echoes(terminal); });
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
    return asked && ended && WIFEXITED(status) && restored;
}
} // namespace

int main(int argc, char **argv) {
    if (argc != 4) {
        return 2;
    }
    const bool list = interrupted_prompt({argv[1], "list", argv[2]});
    const bool extract = interrupted_prompt({argv[1], "extract", argv[2], "-o", argv[3]});
    return list && extract ? 0 : 1;
}
