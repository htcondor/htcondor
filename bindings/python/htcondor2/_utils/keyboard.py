#!/usr/bin/python3

# Copyright 2025 HTCondor Team, Computer Sciences Department,
# University of Wisconsin-Madison, WI.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

import os
import sys
from typing import Optional

IS_WINDOWS = (os.name == "nt")

if IS_WINDOWS:
    import msvcrt
else:
    import termios
    import atexit
    import signal
    from select import select

class KBHit():
    def __init__(self, listen: bool = False) -> None:
        """Initialize terminal listening for non-blocking keyboard input (noop for windows)"""
        self.is_listening = IS_WINDOWS
        # False if standard input is not a terminal (i.e. redirected, piped,
        # or closed), in which case key presses can not be detected and all
        # methods are no-ops
        self.has_terminal = True
        if not IS_WINDOWS:
            # Save the terminal settings
            try:
                self.fd = sys.stdin.fileno()
                self.new_term = termios.tcgetattr(self.fd)
                self.old_term = termios.tcgetattr(self.fd)
            except (AttributeError, ValueError, OSError, termios.error):
                self.has_terminal = False
                return

            # New terminal setting unbuffered
            self.new_term[3] = (self.new_term[3] & ~termios.ICANON & ~termios.ECHO)

            if listen:
                self.listen_term()

            # Support normal-terminal reset at exit
            atexit.register(self.reset_term)

    def __enter__(self):
        """Enter into the listenting terminal setup"""
        self.listen_term()
        return self

    def __exit__(self, exec_type, exec_value, exec_traceback):
        """Exit back into origianl terminal setup"""
        self.reset_term()

    def listening(self) -> bool:
        """Inform program that object is listening for key presses"""
        return self.is_listening

    def reset_term(self) -> None:
        """Reset to original terminal settings"""
        if not IS_WINDOWS and self.is_listening:
            # Restore even if moved to the background (i.e. ^Z then 'bg')
            # since then, so the terminal is not left without echo, but only
            # if nothing else (i.e. the shell, or a program now in the
            # foreground) has changed the settings since
            self.__set_term(self.old_term, background_if_unchanged_from=self.new_term)
            # Nothing more can be done if restoring failed
            self.is_listening = False

    def listen_term(self) -> None:
        """Switch into listenting terminal setup"""
        if not IS_WINDOWS and self.has_terminal and not self.is_listening:
            self.is_listening = self.__set_term(self.new_term)

    def __in_foreground(self) -> bool:
        """Check if in the terminal's foreground process group"""
        try:
            return os.tcgetpgrp(self.fd) == os.getpgrp()
        except OSError:
            return False

    @staticmethod
    def __same_term(a, b) -> bool:
        """
        Compare the flags and speeds of terminal attributes. Ignores PENDIN,
        which the kernel sets on its own (when switching to canonical mode with
        input pending), and the control characters, since termios reports
        VMIN/VTIME as bytes or ints depending on the mode.
        """
        pendin = getattr(termios, "PENDIN", 0)
        return a[:3] == b[:3] and (a[3] & ~pendin) == (b[3] & ~pendin) and a[4:6] == b[4:6]

    def __set_term(self, attributes, background_if_unchanged_from=None) -> bool:
        """
        Apply terminal attributes, returning whether they were applied.
        Changing the attributes of a terminal from a background process (i.e.
        started with '&' or resumed with 'bg') stops the process with SIGTTOU,
        so they are only changed while in the terminal's foreground process
        group. The exception is if background_if_unchanged_from is given and
        the terminal's current attributes still match it, in which case
        SIGTTOU is blocked (which lets the change proceed) while applying them.
        """
        try:
            if self.__in_foreground():
                termios.tcsetattr(self.fd, termios.TCSAFLUSH, attributes)
            elif background_if_unchanged_from is not None and self.__same_term(
                termios.tcgetattr(self.fd), background_if_unchanged_from
            ):
                old_mask = signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGTTOU})
                try:
                    # TCSANOW: TCSAFLUSH would discard input typed for the
                    # foreground process (i.e. the shell)
                    termios.tcsetattr(self.fd, termios.TCSANOW, attributes)
                finally:
                    signal.pthread_sigmask(signal.SIG_SETMASK, old_mask)
            else:
                return False
        except (OSError, termios.error):
            return False
        return True

    def getch(self) -> Optional[str]:
        """Read character from standard input if key has been pressed"""
        if self.__kbhit():
            if IS_WINDOWS:
                return msvcrt.getch().decode('utf-8')
            elif self.is_listening:
                return sys.stdin.read(1)

        return None

    def anyKeyPressed(self) -> bool:
        """Check if 'any' key is pressed"""
        hit = self.__kbhit() == True
        if hit and IS_WINDOWS:
            consume = msvcrt.getch()
        return hit

    def __kbhit(self) -> Optional[bool]:
        """Check if key has been pressed"""
        if IS_WINDOWS:
            return msvcrt.kbhit()
        elif self.is_listening:
            # In the background, input waiting on the terminal is meant for
            # whatever is in the foreground (i.e. the shell), not for us
            if not self.__in_foreground():
                return False
            dr,dw,de = select([sys.stdin], [], [], 0)
            return dr != []
        else:
            return None
