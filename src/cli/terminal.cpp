#include "terminal.hpp"

#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace srf::cli {

namespace {

void put(const std::string& text) {  // 한 번에 써서 로그와 섞이지 않게
  std::fflush(stderr);
  [[maybe_unused]] const auto written = ::write(STDERR_FILENO, text.data(), text.size());
}

}  // namespace

int text_width(const std::string& text) {
  int width = 0;
  for (std::size_t i = 0; i < text.size();) {
    const auto c = static_cast<unsigned char>(text[i]);
    const std::size_t length = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    std::uint32_t code = length == 1 ? c : c & (0x7FU >> length);
    for (std::size_t k = 1; k < length && i + k < text.size(); ++k) code = code << 6 | (static_cast<unsigned char>(text[i + k]) & 0x3FU);
    width += (code >= 0x1100 && code <= 0x115F) || (code >= 0x2E80 && code <= 0xD7A3) || (code >= 0xFF00 && code <= 0xFF60) || code >= 0x1F300 ? 2 : 1;
    i += length;
  }
  return width;
}

std::string fit_line(const std::vector<std::string>& parts, int width, const std::string& between) {
  std::string line;
  for (const auto& part : parts) {
    if (part.empty()) continue;
    std::string longer = line.empty() ? part : line + between + part;
    if (text_width(longer) > width) break;
    line = std::move(longer);
  }
  return line;
}

std::string clock_text(double seconds) {
  const auto s = static_cast<long long>(std::max(0.0, seconds) + 1e-6);
  char text[40];
  if (s >= 3600) std::snprintf(text, sizeof(text), "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
  else std::snprintf(text, sizeof(text), "%02lld:%02lld", s / 60, s % 60);
  return text;
}

std::string bar_text(double fraction, int cells) {
  const int full = static_cast<int>(std::lround(std::clamp(fraction, 0.0, 1.0) * cells));
  std::string out = "[";
  for (int i = 0; i < cells; ++i) out += i < full ? "█" : "░";
  return out + "]";
}

std::string grouped(unsigned long long value) {
  std::string text = std::to_string(value);
  for (auto at = static_cast<int>(text.size()) - 3; at > 0; at -= 3) text.insert(static_cast<std::size_t>(at), ",");
  return text;
}

StatusLine::StatusLine(std::vector<std::string> keys) : keys_(std::move(keys)), terminal_(::isatty(STDERR_FILENO) != 0) {}

StatusLine::~StatusLine() {
  leave();
  if (terminal_ && !line_.empty()) put(line_ + "\n");  // 마지막 상태는 남긴다
}

void StatusLine::leave() {
  if (rows_ == 0) return;
  put("\0337\033[r\033[" + std::to_string(rows_ - 1) + ";1H\033[J\0338");
  rows_ = 0;
}

void StatusLine::say(const std::string& text) {
  leave();
  put(text + "\n");
  state_.clear();
}

void StatusLine::show(const std::string& state, const std::vector<std::string>& parts) {
  const auto now = std::chrono::steady_clock::now();
  const bool changed = state != state_;
  state_ = state;
  if (!terminal_) {
    line_ = fit_line(parts, 1000);
    if (!changed && now - printed_ < std::chrono::seconds(10)) return;
    printed_ = now;
    std::fprintf(stderr, "%s\n", line_.c_str());
    return;
  }
  if (!changed && now - printed_ < std::chrono::milliseconds(200)) return;
  printed_ = now;
  winsize size{};
  if (::ioctl(STDERR_FILENO, TIOCGWINSZ, &size) != 0 || size.ws_row < 4 || size.ws_col < 20) return;
  std::string out;
  if (rows_ != size.ws_row) {  // 처음이거나 창 크기가 바뀌었다
    leave();
    rows_ = size.ws_row;
    out += "\n\n\033[2A\0337\033[1;" + std::to_string(rows_ - 2) + "r\0338";
  }
  line_ = fit_line(parts, size.ws_col - 1);
  out += "\0337\033[" + std::to_string(rows_ - 1) + ";1H\033[K" + line_ + "\033[" + std::to_string(rows_) + ";1H\033[K\033[2m" + fit_line(keys_, size.ws_col - 1, " · ") + "\033[0m\0338";
  put(out);
}

Keys::Keys() {
  // 뒤에서 도는 프로그램이 터미널 설정을 바꾸면 멈춰 세워진다 (SIGTTOU)
  if (::isatty(STDIN_FILENO) == 0 || ::tcgetpgrp(STDIN_FILENO) != ::getpgrp() || ::tcgetattr(STDIN_FILENO, &saved_) != 0) return;
  termios raw = saved_;
  raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));  // Ctrl+C 는 그대로 신호로
  raw.c_cc[VMIN] = 0;
  raw.c_cc[VTIME] = 0;
  active_ = ::tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
}

Keys::~Keys() {
  if (active_) ::tcsetattr(STDIN_FILENO, TCSANOW, &saved_);
}

Keys::Key Keys::read() {
  if (!active_) return None;
  char c = 0;
  if (::read(STDIN_FILENO, &c, 1) != 1) return None;
  if (c == ' ') return Space;
  char rest[2] = {};
  if (c != '\033' || ::read(STDIN_FILENO, rest, 2) != 2 || (rest[0] != '[' && rest[0] != 'O')) return None;
  char more[3] = {};  // Shift+화살표 = ESC [ 1 ; 2 C
  if (rest[1] == '1') return ::read(STDIN_FILENO, more, 3) != 3 || more[0] != ';' || more[1] != '2' ? None : more[2] == 'C' ? ShiftRight : more[2] == 'D' ? ShiftLeft : None;
  return rest[1] == 'A' ? Up : rest[1] == 'B' ? Down : rest[1] == 'C' ? Right : rest[1] == 'D' ? Left : None;
}

}  // namespace srf::cli
