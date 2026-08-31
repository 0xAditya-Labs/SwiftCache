// TODO (Antigravity, Phase 2):
// - A single feed() containing exactly one full command → one command
//   extracted, buffer empty after.
// - A single feed() containing TWO full commands concatenated → two
//   commands extracted in order via repeated try_extract_command() calls.
// - A command split across two feed() calls (e.g. feed("SET foo ba"),
//   then feed("r 5\r\n")) → try_extract_command() returns nullopt after
//   the first feed, and the correct full command after the second. This
//   is the exact split-delimiter case discussed for TCP byte-stream
//   parsing — see README > Architecture Decisions > Protocol.
// - A malformed line → Command{type=UNKNOWN} returned, buffer correctly
//   advances past it (parser doesn't get stuck).

int main() {
    return 0;
}
