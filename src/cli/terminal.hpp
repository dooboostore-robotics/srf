#pragma once

// 터미널 맨 아래의 상태 줄과 키 (srf bag play · record).
#include <termios.h>

#include <chrono>
#include <string>
#include <vector>

namespace srf::cli {

// 터미널이면 맨 아래 두 줄을 제자리에서 고쳐 쓴다: 위쪽만 구르게 해 두어 (scroll region) 로그가 끼어들어도 깨지지 않는다.
// 터미널이 아니면 (파이프 · 로그) 상태가 바뀔 때와 10초마다 보통 한 줄.
class StatusLine {
 public:
  explicit StatusLine(std::vector<std::string> keys);
  ~StatusLine();
  StatusLine(const StatusLine&) = delete;
  StatusLine& operator=(const StatusLine&) = delete;

  // parts: 앞의 것이 중요하다. 좁으면 뒤부터 뺀다. state 가 바뀌면 파이프에도 바로 찍는다
  void show(const std::string& state, const std::vector<std::string>& parts);
  void say(const std::string& text);  // 상태 줄 위에 한 줄. 상태 줄은 다음 show 가 다시 그린다

 private:
  void leave();

  const std::vector<std::string> keys_;
  const bool terminal_;
  int rows_ = 0;
  std::string state_, line_;
  std::chrono::steady_clock::time_point printed_{};
};

// 바로바로 읽는 키. 표준 입력이 터미널이고 앞에서 돌 때만 켜고, 사라질 때 터미널 설정을 되돌린다
class Keys {
 public:
  enum Key { None, Space, Left, Right, ShiftLeft, ShiftRight, Up, Down };
  Keys();
  ~Keys();
  Keys(const Keys&) = delete;
  Keys& operator=(const Keys&) = delete;
  [[nodiscard]] bool active() const { return active_; }
  Key read();  // 기다리지 않는다

 private:
  bool active_ = false;
  termios saved_{};
};

int text_width(const std::string& text);                                            // 터미널의 칸 수 (한글은 둘)
std::string fit_line(const std::vector<std::string>& parts, int width, const std::string& between = "  ");  // 뒤부터 빼서 width 칸 안에
std::string clock_text(double seconds);                                            // 00:42 · 1:02:03
std::string bar_text(double fraction, int cells = 12);                             // [████░░░░░░░░]
std::string grouped(unsigned long long value);                                     // 1,204

}  // namespace srf::cli
