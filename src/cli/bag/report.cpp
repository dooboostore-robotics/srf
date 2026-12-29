// srf bag report — 녹화의 내용을 살펴 결론 한 줄 · 볼 것 · 표로 찍는다. -o 를 주면 같은 것을 그래프와 함께 웹 페이지 한 장으로 (외부 파일 없음).
#include "report.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../common.hpp"
#include "../terminal.hpp"
#include "srf_engine/net/message_origin.hpp"
#include "srf_engine/util/i18n/language.hpp"
#include "srf_engine/util/i18n/text.hpp"
#include "srf_engine/util/i18n/error.hpp"

namespace srf::cli {

namespace {

[[gnu::format(printf, 1, 2)]] std::string format(const char* pattern, ...) {
  char out[256];
  va_list args;
  va_start(args, pattern);
  std::vsnprintf(out, sizeof(out), pattern, args);
  va_end(args);
  return out;
}
std::string percent(double share) { return format(share > 0.0 && share < 0.001 ? "<0.1%%" : "%.1f%%", 100.0 * share); }
std::string seconds(double value) { return std::abs(value) < 0.0005 ? "0 ms" : std::abs(value) < 1.0 ? format("%.0f ms", 1000.0 * value) : format("%.2f s", value); }
std::string whole(std::uint64_t value) { return grouped(value); }
double at(const BagSummary& s, std::uint64_t ns) { return static_cast<double>(ns - s.begin) * 1e-9; }
constexpr double kOtherClock = 60.0;  // 이보다 벌어진 시각은 늦음이 아니라 다른 시계다 (시뮬레이션 시간)

bool gravity_missing(const ImuSummary& imu) { return imu.accel < 9.0 || imu.accel > 10.6; }

std::vector<std::string> findings_of(const BagSummary& s) {
  std::vector<std::string> out;
  for (const auto& [file, synced] : s.unfinished) out.push_back(std::filesystem::path(file).filename().string() + ": " + cut_text(synced));
  for (auto& line : s.lines()) out.push_back(std::move(line));
  for (const auto& [service, c] : s.calls)
    if (c.failed > 0) out.push_back(text("srf.report.of_calls_failed", service.c_str(), whole(c.failed).c_str(), whole(c.calls).c_str()));
  if (s.skipped_chunks) out.push_back(tr("srf.report.some_compressed_parts_could_not"));
  for (const auto& t : s.topics) {
    if (t.latched || t.command) continue;
    if (t.long_gaps > 0) out.push_back(text("srf.report.nothing_for_at_gaps_in", t.topic.c_str(), seconds(static_cast<double>(t.max_gap) * 1e-9).c_str(), clock_text(at(s, t.max_gap_at)).c_str(), t.long_gaps));
    if (t.period > 0 && s.end - t.last > std::max<std::uint64_t>(5 * t.period, 1000000000ULL))
      out.push_back(text("srf.report.stopped_before_the_end", t.topic.c_str(), seconds(static_cast<double>(s.end - t.last) * 1e-9).c_str()));
    if (t.stamp_backwards > 0 || t.backwards > 0) out.push_back(text("srf.report.time_goes_back_times", t.topic.c_str(), std::max(t.stamp_backwards, t.backwards)));
    if (t.late && std::abs(*t.late) < kOtherClock && *t.late_worst > 0.5) out.push_back(text("srf.report.arrives_late_up_to", t.topic.c_str(), seconds(*t.late_worst).c_str()));
  }
  for (const auto& i : s.images) {
    if (i.missing * 50 > i.count) out.push_back(text("srf.report.frames_missing", i.topic.c_str(), whole(i.missing).c_str(), percent(static_cast<double>(i.missing) / static_cast<double>(i.missing + i.count)).c_str()));
    if (i.blurred && *i.blurred > 0.05) out.push_back(text("srf.report.of_the_frames_are_blurred", i.topic.c_str(), percent(*i.blurred).c_str()));
    if (i.empty && *i.empty > 0.4) out.push_back(text("srf.report.of_the_depth_is_empty", i.topic.c_str(), percent(*i.empty).c_str()));
    if (!i.color.empty() && i.color_offset > 0.02) out.push_back(text("srf.report.and_are_apart", i.topic.c_str(), i.color.c_str(), seconds(i.color_offset).c_str()));
  }
  for (const auto& i : s.imus) {
    if (i.invalid > 0) out.push_back(text("srf.report.values_are_not_numbers", i.topic.c_str(), whole(i.invalid).c_str()));
    if (gravity_missing(i)) out.push_back(text("srf.report.acceleration_is_usually_m_s", i.topic.c_str(), i.accel));
  }
  for (const auto& o : s.odoms)
    if (o.jumps > 0) out.push_back(text("srf.report.jumps_by_up_to_m", o.topic.c_str(), o.max_jump, o.jumps));
  int errors = 0;
  for (const auto& [level, count] : s.log_levels) errors += level >= 40 ? count : 0;
  if (errors > 0) out.push_back(text("srf.report.error_logs", errors));
  return out;
}

std::string html(std::string_view text) {
  std::string out;
  for (const char c : text) {
    switch (c) {
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '&': out += "&amp;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

std::string sparkline(const std::vector<std::uint32_t>& counts) {
  if (counts.empty()) return {};
  // 긴 녹화도 120 칸으로: 칸마다 가장 적은 초를 보여 끊긴 곳이 묻히지 않게
  const std::size_t bars = std::min<std::size_t>(120, counts.size());
  const double peak = std::max<double>(1.0, *std::max_element(counts.begin(), counts.end()));
  std::ostringstream svg;
  svg << "<svg class=\"spark\" viewBox=\"0 0 " << bars << " 24\" preserveAspectRatio=\"none\" aria-hidden=\"true\">";
  for (std::size_t i = 0; i < bars; ++i) {
    const auto from = counts.begin() + static_cast<std::ptrdiff_t>(i * counts.size() / bars), to = counts.begin() + static_cast<std::ptrdiff_t>((i + 1) * counts.size() / bars);
    const double h = std::max(1.0, 24.0 * *std::min_element(from, to) / peak);
    svg << "<rect x=\"" << i << "\" y=\"" << 24.0 - h << "\" width=\"0.8\" height=\"" << h << "\"/>";
  }
  svg << "</svg>";
  return svg.str();
}

double nice_step(double span, int lines) {
  const double raw = std::max(span, 1e-9) / lines, power = std::pow(10.0, std::floor(std::log10(raw)));
  for (const double step : {1.0, 2.0, 5.0})
    if (raw <= step * power) return step * power;
  return 10.0 * power;
}

struct Line {
  std::string name;
  std::vector<std::pair<double, double>> points;
};

// 눈금이 있는 그림. equal: 가로 세로가 같은 자 (길), 아니면 시간 그래프 (따라 읽는 줄이 붙는다)
std::string chart(std::vector<Line> lines, bool equal, const std::string& x_name, const std::string& y_name) {
  double x0 = 1e18, x1 = -1e18, y0 = equal ? 1e18 : 0.0, y1 = equal ? -1e18 : 0.0;
  for (auto& line : lines) {
    for (const auto& [x, y] : line.points) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
  }
  if (x1 < x0) return {};
  if (equal) {  // 좁은 길도 (제자리 · 곧은 길) 알아볼 만한 폭으로
    const double pad = std::max({0.25, 0.05 * (x1 - x0), 0.05 * (y1 - y0)}), more_x = std::max(0.0, 0.3 * (y1 - y0) - (x1 - x0)) / 2, more_y = std::max(0.0, 0.3 * (x1 - x0) - (y1 - y0)) / 2;
    x0 -= pad + more_x, x1 += pad + more_x, y0 -= pad + more_y, y1 += pad + more_y;
  }
  const double left = 52, top = 10, width = equal ? 460 : 860;
  const double step_x = nice_step(equal ? std::max({x1 - x0, y1 - y0, 0.5}) : x1 - x0, equal ? 5 : 8), step_y = equal ? step_x : nice_step(std::max(y1 - y0, 1e-3), 4);
  if (equal || y0 < 0.0) y0 = std::floor(y0 / step_y) * step_y;
  y1 = std::ceil(y1 / step_y) * step_y;
  if (equal) x0 = std::floor(x0 / step_x) * step_x, x1 = std::ceil(x1 / step_x) * step_x;
  if (y1 <= y0) y1 = y0 + step_y;
  if (x1 <= x0) x1 = x0 + step_x;
  double w = width - left - 12, h = equal ? w * (y1 - y0) / (x1 - x0) : 180.0;
  if (h > 460.0) w *= 460.0 / h, h = 460.0;  // 길쭉한 길
  const auto px = [&](double x) { return left + (x - x0) / (x1 - x0) * w; };
  const auto py = [&](double y) { return top + (y1 - y) / (y1 - y0) * h; };
  std::ostringstream svg;
  svg.precision(5);
  if (lines.size() > 1) {
    svg << "<p class=\"legend\">";
    for (std::size_t i = 0; i < lines.size(); ++i) svg << "<span class=\"s" << i + 1 << "\"></span>" << html(lines[i].name) << " ";
    svg << "</p>";
  }
  svg << "<svg class=\"chart\" viewBox=\"0 0 " << left + w + 12 << " " << top + h + 38 << "\" style=\"max-width:" << left + w + 12 << "px\" role=\"img\" aria-label=\"" << html(y_name + " / " + x_name) << "\"";
  if (!equal) svg << " data-x0=\"" << x0 << "\" data-x1=\"" << x1 << "\" data-left=\"" << left << "\" data-width=\"" << w << "\"";
  svg << ">";
  const auto label = [](double value) { return format("%g", std::abs(value) < 1e-9 ? 0.0 : std::round(value * 1e6) / 1e6); };
  for (double y = std::ceil(y0 / step_y - 1e-6) * step_y; y <= y1 + step_y * 1e-6; y += step_y)
    svg << "<line x1=\"" << left << "\" x2=\"" << left + w << "\" y1=\"" << py(y) << "\" y2=\"" << py(y) << "\"/><text x=\"" << left - 6 << "\" y=\"" << py(y) + 4 << "\" text-anchor=\"end\">" << label(y) << "</text>";
  for (double x = std::ceil(x0 / step_x - 1e-6) * step_x; x <= x1 + step_x * 1e-6; x += step_x) {
    if (equal) svg << "<line x1=\"" << px(x) << "\" x2=\"" << px(x) << "\" y1=\"" << top << "\" y2=\"" << top + h << "\"/>";
    svg << "<text x=\"" << px(x) << "\" y=\"" << top + h + 16 << "\" text-anchor=\"middle\">" << label(x) << "</text>";
  }
  svg << "<text x=\"" << left + w << "\" y=\"" << top + h + 33 << "\" text-anchor=\"end\">" << html(x_name) << "</text><text x=\"" << left + 4 << "\" y=\"" << top + 11 << "\">" << html(y_name) << "</text>";
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const auto& points = lines[i].points;
    const std::size_t every = std::max<std::size_t>(1, points.size() / 2000);
    svg << "<polyline class=\"s" << i + 1 << "\" data-name=\"" << html(lines[i].name) << "\" points=\"";
    for (std::size_t k = 0; k < points.size(); k += every) svg << px(points[k].first) << "," << py(points[k].second) << " ";
    svg << "\"";
    if (!equal) {
      svg << " data-y=\"";
      for (std::size_t k = 0; k < points.size(); k += every) svg << format("%.3g", points[k].second) << " ";
      svg << "\"";
    }
    svg << "/>";
    if (equal && !points.empty() && i == 0) {
      const auto mark = [&](const std::pair<double, double>& p, const char* name, const char* kind, double drop) {
        const bool right = px(p.first) > left + 0.7 * w;  // 오른쪽 끝에서는 글을 왼쪽에
        svg << "<circle class=\"" << kind << "\" cx=\"" << px(p.first) << "\" cy=\"" << py(p.second) << "\" r=\"5\"/><text class=\"mark\" text-anchor=\"" << (right ? "end" : "start") << "\" x=\"" << px(p.first) + (right ? -9 : 9) << "\" y=\"" << py(p.second) + drop << "\">" << html(name) << "</text>";
      };
      mark(points.front(), tr("srf.report.start"), "start", -6);
      mark(points.back(), tr("srf.report.end"), "end", 15);
    }
  }
  svg << "</svg>";
  return svg.str();
}

}  // namespace

Report make_report(const BagSummary& s) {
  Report out;
  out.findings = findings_of(s);
  out.verdict = s.total == 0 ? std::string(tr("srf.report.the_recording_is_empty")) : out.findings.empty() ? std::string(tr("srf.report.nothing_wrong_found")) : text("srf.report.to_look_at", out.findings.size());

  ReportTable topics{tr("srf.report.topics"), tr("srf.report.usual_the_usual_time_between"),
                     {tr("srf.report.topic"), tr("srf.report.type"), tr("srf.report.count"), "Hz", tr("srf.report.usual"), tr("srf.report.gaps"), tr("srf.report.longest"), tr("srf.report.late"), tr("srf.report.back_in_time"), tr("srf.report.size"), tr("srf.report.share")}, 2, {}};
  std::uint64_t bytes = 0;
  for (const auto& t : s.topics) bytes += t.bytes;
  for (const auto& t : s.topics) {
    if (t.type == "srf_msgs/ServiceEvent") continue;  // 아래 표에
    const bool gaps = t.period > 0;
    const std::string late = !t.late ? "-" : std::abs(*t.late) > kOtherClock ? tr("srf.report.other_clock") : seconds(*t.late);
    topics.rows.push_back({{t.topic, t.type, whole(t.count), t.hz > 0.0 && !t.latched ? format("%.1f", t.hz) : "-", gaps ? seconds(static_cast<double>(t.period) * 1e-9) : "-", gaps ? std::to_string(t.long_gaps) : "-",
                            gaps ? seconds(static_cast<double>(t.max_gap) * 1e-9) : "-", late, t.latched ? "-" : std::to_string(std::max(t.backwards, t.stamp_backwards)), human_bytes(static_cast<double>(t.bytes)),
                            percent(bytes > 0 ? static_cast<double>(t.bytes) / static_cast<double>(bytes) : 0.0)},
                           (t.long_gaps > 0 && !t.command) || t.backwards + t.stamp_backwards > 0});
  }
  out.tables.push_back(std::move(topics));

  if (!s.images.empty()) {
    ReportTable table{tr("srf.report.images"), tr("srf.report.blurred_far_less_sharp_than"),
                      {tr("srf.report.topic"), tr("srf.report.format"), tr("srf.report.count"), tr("srf.report.missing"), tr("srf.report.blurred"), tr("srf.report.empty_depth"), tr("srf.report.worst_frame"), tr("srf.report.to_color"), tr("srf.report.to_color_worst")}, 2, {}};
    for (const auto& i : s.images) {
      const bool paired = !i.color.empty();
      table.rows.push_back({{i.topic, format("%ux%u %s", i.width, i.height, i.encoding.substr(0, 40).c_str()), whole(i.count), whole(i.missing), i.blurred ? percent(*i.blurred) : i.encoding == "jpeg" ? tr("srf.report.not_known") : "-",
                             i.empty ? percent(*i.empty) : "-", i.empty_worst ? percent(*i.empty_worst) : "-", paired ? seconds(i.color_offset) : "-", paired ? seconds(i.color_offset_worst) : "-"},
                            i.missing * 50 > i.count || (i.blurred && *i.blurred > 0.05) || (i.empty && *i.empty > 0.4)});
    }
    out.tables.push_back(std::move(table));
  }
  if (!s.imus.empty()) {
    ReportTable table{"IMU", tr("srf.report.at_rest_the_acceleration_is"), {tr("srf.report.topic"), tr("srf.report.usual_acceleration"), tr("srf.report.largest"), tr("srf.report.fastest_turn"), tr("srf.report.spikes"), tr("srf.report.not_numbers")}, 1, {}};
    for (const auto& i : s.imus)
      table.rows.push_back({{i.topic, format("%.2f m/s²", i.accel), format("%.1f m/s²", i.accel_max), format("%.2f rad/s", i.gyro_max), whole(i.spikes), whole(i.invalid)}, i.invalid > 0 || gravity_missing(i)});
    out.tables.push_back(std::move(table));
  }
  if (!s.scans.empty()) {
    ReportTable table{tr("srf.report.lidar"), tr("srf.report.a_spike_is_one_beam"), {tr("srf.report.topic"), tr("srf.report.nearest"), tr("srf.report.farthest"), tr("srf.report.beams_with_a_value"), tr("srf.report.spikes")}, 1, {}};
    for (const auto& i : s.scans) table.rows.push_back({{i.topic, format("%.2f m", i.nearest), format("%.2f m", i.farthest), percent(i.valid), percent(i.spikes)}, false});
    out.tables.push_back(std::move(table));
  }
  if (!s.odoms.empty()) {
    ReportTable table{tr("srf.report.movement"), tr("srf.report.a_stop_is_longer_than"), {tr("srf.report.topic"), tr("srf.report.distance"), tr("srf.report.top_speed"), tr("srf.report.stops"), tr("srf.report.stopped_for"), tr("srf.report.jumps"), tr("srf.report.start_to_end")}, 1, {}};
    for (const auto& o : s.odoms)
      table.rows.push_back({{o.topic, format("%.2f m", o.distance), format("%.2f m/s", o.max_speed), std::to_string(o.stops), seconds(o.stopped), std::to_string(o.jumps),
                             format("%.2f m", std::hypot(o.path.back().x - o.path.front().x, o.path.back().y - o.path.front().y))},
                            o.jumps > 0});
    out.tables.push_back(std::move(table));
  }
  if (!s.follows.empty()) {
    ReportTable table{tr("srf.report.command_and_result"), tr("srf.report.delay_the_shift_that_fits"), {tr("srf.report.command"), tr("srf.report.delay"), tr("srf.report.difference_rms"), tr("srf.report.largest")}, 1, {}};
    for (const auto& f : s.follows) table.rows.push_back({{f.name, seconds(f.delay), format("%.3f %s", f.error, f.unit.c_str()), format("%.3f %s", f.worst, f.unit.c_str())}, false});
    out.tables.push_back(std::move(table));
  }
  {
    ReportTable table{tr("srf.report.services_and_actions"), s.calls.empty() ? tr("srf.report.not_in_this_file_no") : tr("srf.report.a_goal_is_a_call"),
                      {tr("srf.report.service"), tr("srf.report.calls"), tr("srf.report.failed"), tr("srf.report.longest"), tr("srf.report.called_by"), tr("srf.report.note")}, 1, {}};
    for (const auto& [name, c] : s.calls) {
      std::string callers;
      for (const auto& caller : c.callers) callers += (callers.empty() ? "" : ", ") + caller;
      table.rows.push_back({{name, whole(c.calls), whole(c.failed), seconds(c.slowest), callers, c.last_error.empty() ? c.withheld ? tr("srf.report.contents_left_out") : "" : c.last_error}, c.failed > 0});
    }
    out.tables.push_back(std::move(table));
  }
  if (!s.apps.empty()) {
    ReportTable table{tr("srf.report.apps"), "", {tr("srf.report.app"), tr("srf.report.nodes"), tr("srf.report.parameters"), tr("srf.report.left_at")}, 1, {}};
    for (const auto& [id, app] : s.apps) {
      const auto left = std::strtod(app.left.c_str(), nullptr) - static_cast<double>(s.begin) * 1e-9;
      table.rows.push_back({{srf_engine::net::app_tag(app.name.empty() ? "?" : app.name, std::strtoull(id.c_str(), nullptr, 16)), std::to_string(app.nodes), std::to_string(app.parameters), app.left.empty() ? "-" : clock_text(std::max(0.0, left))}, !app.left.empty()});
    }
    out.tables.push_back(std::move(table));
  }
  if (!s.warnings.empty()) {
    ReportTable table{tr("srf.report.warnings_and_errors"), "", {tr("srf.report.time_s"), tr("srf.report.level"), tr("srf.report.node"), tr("srf.report.message"), tr("srf.report.source")}, 5, {}};
    for (const auto& w : s.warnings)
      table.rows.push_back({{format("%.3f", w.stamp), std::string(srf_engine::log_level_name(static_cast<srf_engine::LogLevel>(w.level))), w.name, w.message, std::filesystem::path(w.file).filename().string() + ":" + std::to_string(w.line)}, w.level >= 40});
    out.tables.push_back(std::move(table));
  }
  return out;
}

ReportTable compare(const BagSummary& a, const BagSummary& b) {
  const std::filesystem::path left_file(a.files.front()), right_file(b.files.front());
  const auto name = [&](const std::filesystem::path& file) {  // 이름이 같으면 폴더까지
    return left_file.filename() == right_file.filename() ? (file.parent_path().filename() / file.filename()).string() : file.filename().string();
  };
  ReportTable table{tr("srf.report.side_by_side"), "", {"", name(left_file), name(right_file)}, 1, {}};
  const auto add = [&](const std::string& what, std::string left, std::string right, bool warn = false) { table.rows.push_back({{what, std::move(left), std::move(right)}, warn}); };
  add(tr("srf.report.duration"), seconds(a.seconds()), seconds(b.seconds()));
  add(tr("srf.report.messages"), whole(a.total), whole(b.total));
  add(tr("srf.report.size"), human_bytes(static_cast<double>(a.file_bytes)), human_bytes(static_cast<double>(b.file_bytes)));
  add(tr("srf.report.things_to_look_at"), std::to_string(findings_of(a).size()), std::to_string(findings_of(b).size()));
  const auto find = [](const auto& list, const std::string& topic) { return std::find_if(list.begin(), list.end(), [&](const auto& item) { return item.topic == topic; }); };
  // 한쪽에만 있는 것은 "-"
  const auto both = [&](const auto& left, const auto& right, const auto& row) {
    for (const auto& item : left) {
      const auto other = find(right, item.topic);
      row(item.topic, &item, other == right.end() ? nullptr : &*other);
    }
    for (const auto& item : right)
      if (find(left, item.topic) == left.end()) row(item.topic, static_cast<decltype(&item)>(nullptr), &item);
  };
  both(a.topics, b.topics, [&](const std::string& topic, const TopicSummary* x, const TopicSummary* y) {
    const auto cell = [](const TopicSummary* t) { return t == nullptr ? std::string("-") : t->latched || t->hz <= 0.0 ? whole(t->count) : format("%.1f Hz", t->hz) + (t->long_gaps > 0 ? ", " + text("srf.report.gaps_2", t->long_gaps) : ""); };
    add(topic, cell(x), cell(y), x == nullptr || y == nullptr);
  });
  both(a.images, b.images, [&](const std::string& topic, const ImageSummary* x, const ImageSummary* y) {
    const auto cell = [](const ImageSummary* i) { return i == nullptr ? std::string("-") : text("srf.report.missing_2", whole(i->missing).c_str()) + (i->blurred ? ", " + text("srf.report.blurred_2", percent(*i->blurred).c_str()) : "") + (i->empty ? ", " + text("srf.report.empty", percent(*i->empty).c_str()) : ""); };
    add(topic, cell(x), cell(y));
  });
  both(a.odoms, b.odoms, [&](const std::string& topic, const OdomSummary* x, const OdomSummary* y) {
    const auto cell = [](const OdomSummary* o) { return o == nullptr ? std::string("-") : format("%.2f m, %.2f m/s", o->distance, o->max_speed) + (o->jumps > 0 ? ", " + text("srf.report.jumps_2", o->jumps) : ""); };
    add(topic + ": " + tr("srf.report.distance") + ", " + tr("srf.report.top_speed"), cell(x), cell(y));
  });
  for (const auto& x : a.follows)
    for (const auto& y : b.follows) {
      if (x.name != y.name) continue;
      const auto cell = [](const FollowSummary& f) { return seconds(f.delay) + format(", %.3f %s", f.error, f.unit.c_str()); };
      add(x.name + ": " + tr("srf.report.delay") + ", " + tr("srf.report.difference_rms"), cell(x), cell(y));
    }
  return table;
}

std::string report_text(const Report& report) {
  std::string out;
  for (const auto& finding : report.findings) out += "  - " + finding + "\n";
  for (const auto& table : report.tables) {
    out += "\n" + table.title + "\n";
    const std::size_t shown = table.title == tr("srf.report.warnings_and_errors") ? std::min<std::size_t>(10, table.rows.size()) : table.rows.size();
    std::vector<int> widths;
    if (shown > 0)
      for (const auto& head : table.head) widths.push_back(text_width(head));
    for (std::size_t r = 0; r < shown; ++r)
      for (std::size_t c = 0; c < table.rows[r].cells.size(); ++c) widths[c] = std::max(widths[c], text_width(table.rows[r].cells[c]));
    const auto line = [&](const std::vector<std::string>& cells, bool warn) {
      std::string row = warn ? "! " : "  ";
      for (std::size_t c = 0; c < cells.size(); ++c) {
        const std::string pad(static_cast<std::size_t>(widths[c] - text_width(cells[c])), ' ');
        row += (c > 0 ? "  " : "") + (c < table.texts ? cells[c] + pad : pad + cells[c]);
      }
      out += row.substr(0, row.find_last_not_of(' ') + 1) + "\n";
    };
    if (shown > 0) line(table.head, false);
    for (std::size_t r = 0; r < shown; ++r) line(table.rows[r].cells, table.rows[r].warn);
    if (shown < table.rows.size()) out += "  " + text("srf.report.and_more", table.rows.size() - shown) + "\n";
    if (shown == 0) out += "  " + table.note + "\n";
  }
  return out;
}

std::string report_html(const BagSummary& s, const Report& report) {
  std::ostringstream body;
  body << "<header><h1>";
  for (const auto& file : s.files) body << html(std::filesystem::path(file).filename().string()) << " ";
  body << "</h1><p class=\"muted\">" << html(clock_text(s.seconds())) << " · " << html(text("srf.report.messages_2", whole(s.total).c_str())) << " · " << html(text("srf.report.topics_2", s.topics.size())) << " · " << html(human_bytes(static_cast<double>(s.file_bytes)))
       << "</p><p class=\"verdict " << (report.findings.empty() ? "good" : "warn") << "\">" << (report.findings.empty() ? "✓ " : "! ") << html(report.verdict) << "</p>";
  if (!report.findings.empty()) {
    body << "<ul>";
    for (const auto& finding : report.findings) body << "<li>" << html(finding) << "</li>";
    body << "</ul>";
  }
  body << "</header>";
  for (std::size_t t = 0; t < report.tables.size(); ++t) {
    const auto& table = report.tables[t];
    const bool topics = table.title == tr("srf.report.topics");
    body << "<section><h2>" << html(table.title) << "</h2>";
    if (!table.note.empty()) body << "<p class=\"muted\">" << html(table.note) << "</p>";
    if (table.title == tr("srf.report.movement") && !s.odoms.empty()) {
      std::vector<Line> lines;
      for (const auto& odom : s.odoms) {
        if (lines.size() == 3) break;  // 넷째부터는 색을 가리기 어렵다: 표에는 다 있다
        lines.push_back({odom.topic, {}});
        for (const auto& p : odom.path) lines.back().points.emplace_back(p.x, p.y);
      }
      body << chart(std::move(lines), true, "x (m)", "y (m)");
    }
    if (table.title == tr("srf.report.command_and_result"))
      for (const auto& f : s.follows) {
        const auto points = [&](const std::vector<Sample>& series, bool held) {  // held: 명령은 다음 명령까지 그대로다 (계단)
          std::vector<std::pair<double, double>> out;
          for (const auto& sample : series) {
            if (held && !out.empty() && out.back().second != sample.value) out.emplace_back(sample.time - static_cast<double>(s.begin) * 1e-9, out.back().second);
            out.emplace_back(sample.time - static_cast<double>(s.begin) * 1e-9, sample.value);
          }
          return out;
        };
        body << "<h3>" << html(f.name) << "</h3>" << chart({{tr("srf.report.command_2"), points(f.command, true)}, {tr("srf.report.result"), points(f.actual, false)}}, false, tr("srf.report.time_s"), f.unit);
      }
    if (!table.rows.empty()) {
      body << "<div class=\"scroll\"><table><thead><tr>";
      for (std::size_t c = 0; c < table.head.size(); ++c) body << "<th" << (c >= table.texts ? " class=\"num\"" : "") << ">" << html(table.head[c]) << "</th>";
      if (topics) body << "<th>" << html(tr("srf.report.messages_per_second")) << "</th>";
      body << "</tr></thead><tbody>";
      for (std::size_t r = 0; r < table.rows.size(); ++r) {
        const auto& row = table.rows[r];
        body << "<tr" << (row.warn ? " class=\"warn\"" : "") << ">";
        for (std::size_t c = 0; c < row.cells.size(); ++c) body << "<td" << (c >= table.texts ? " class=\"num\"" : "") << ">" << (c == 0 && row.warn ? "<b>!</b> " : "") << html(row.cells[c]) << "</td>";
        if (topics) body << "<td>" << sparkline(s.topics[r].per_second) << "</td>";
        body << "</tr>";
      }
      body << "</tbody></table></div>";
    }
    body << "</section>";
  }
  std::ostringstream out;
  out << R"(<!doctype html><html lang=")" << srf_engine::i18n::language() << R"("><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>srf bag report</title><style>
:root{color-scheme:light;--bg:#fff;--fg:#191919;--muted:#666;--line:#e4e4e4;--warn:#9a5200;--good:#00700f;--s1:#257de0;--s2:#f47230;--s3:#00b894}
@media (prefers-color-scheme:dark){:root{color-scheme:dark;--bg:#191919;--fg:#efefef;--muted:#9c9c9c;--line:#333;--warn:#f0a94a;--good:#3ccb52;--s1:#338ced;--s2:#e76624;--s3:#00a888}}
body{margin:0;padding:28px 20px;background:var(--bg);color:var(--fg);font:14px/1.55 system-ui,-apple-system,sans-serif}
header,section{max-width:1160px;margin:0 auto 36px}h1{font-size:21px;margin:0;overflow-wrap:anywhere}h2{font-size:16px;margin:0 0 4px}h3{font-size:14px;margin:18px 0 0}p{margin:4px 0 10px;max-width:80ch}ul{margin:6px 0;padding-left:20px}
.muted{color:var(--muted)}.verdict{font-size:17px;font-weight:600;margin:14px 0 4px}.verdict.warn,tr.warn td:first-child{color:var(--warn)}.verdict.good{color:var(--good)}
.scroll{overflow-x:auto}table{border-collapse:collapse;min-width:100%}th,td{padding:5px 12px 5px 0;border-bottom:1px solid var(--line);text-align:left;white-space:nowrap}th{font-weight:600;font-size:12px;color:var(--muted)}
.num{text-align:right;font-variant-numeric:tabular-nums}.spark{width:180px;height:22px;display:block}.spark rect{fill:var(--s1)}
.chart{width:100%;display:block;margin:6px 0 14px}.chart line{stroke:var(--line)}.chart text{fill:var(--muted);font-size:11px}.chart text.mark{fill:var(--fg)}.chart polyline{fill:none;stroke-width:2;stroke-linejoin:round}
.chart .s1{stroke:var(--s1)}.chart .s2{stroke:var(--s2)}.chart .s3{stroke:var(--s3)}.chart circle{stroke:var(--bg);stroke-width:2;fill:var(--fg)}.chart line.at{stroke:var(--muted)}
.legend span{display:inline-block;width:14px;height:3px;margin:0 6px 3px 0;vertical-align:middle}.legend span+span,.legend span:not(:first-child){margin-left:14px}.legend .s1{background:var(--s1)}.legend .s2{background:var(--s2)}.legend .s3{background:var(--s3)}
#tip{position:fixed;pointer-events:none;background:var(--bg);border:1px solid var(--line);border-radius:4px;padding:4px 8px;font-size:12px;font-variant-numeric:tabular-nums;white-space:pre}
</style></head><body>)" << body.str() << R"(<div id="tip" hidden></div><script>
const tip=document.getElementById('tip');
for(const svg of document.querySelectorAll('svg[data-x0]')){
  const d=svg.dataset,x0=+d.x0,x1=+d.x1,left=+d.left,width=+d.width;
  const at=svg.appendChild(document.createElementNS('http://www.w3.org/2000/svg','line'));at.setAttribute('class','at');at.setAttribute('visibility','hidden');
  const series=[...svg.querySelectorAll('polyline')].map(p=>({name:p.dataset.name,x:p.getAttribute('points').trim().split(' ').map(q=>+q.split(',')[0]),y:p.dataset.y.trim().split(' ')}));
  svg.addEventListener('pointermove',e=>{
    const box=svg.getBoundingClientRect(),x=Math.min(left+width,Math.max(left,(e.clientX-box.left)*svg.viewBox.baseVal.width/box.width));
    at.setAttribute('x1',x);at.setAttribute('x2',x);at.setAttribute('y1',10);at.setAttribute('y2',190);at.setAttribute('visibility','visible');
    tip.textContent=[(x0+(x-left)/width*(x1-x0)).toFixed(2)+' s',...series.map(s=>{let i=s.x.findIndex(v=>v>x);i=i<0?s.x.length-1:Math.max(0,i-1);return s.name+'  '+s.y[i];})].join('\n');
    tip.hidden=false;tip.style.left=Math.min(innerWidth-180,e.clientX+14)+'px';tip.style.top=e.clientY+14+'px';
  });
  svg.addEventListener('pointerleave',()=>{tip.hidden=true;at.setAttribute('visibility','hidden');});
}
</script></body></html>
)";
  return out.str();
}

int bag_report(const srf_engine::Args& args) {
  const std::string output = args.get("-o", args.get("--output")), other = args.get("--compare");
  if (args.positional().empty()) {
    std::fprintf(stderr, "usage: srf bag report FILE... [--compare FILE] [-o FILE.html]\n");
    return 2;
  }
  auto inputs = args.positional();
  if (!other.empty()) inputs.push_back(other);
  if (!output.empty()) refuse_recording(output, inputs);  // 녹화는 다시 못 찍는다
  const BagSummary summary = summarize(args.positional());
  Report report = make_report(summary);
  if (!other.empty()) report.tables.insert(report.tables.begin(), compare(summary, summarize({other})));
  std::printf("%s  %s · %s · %s · %s\n%s\n", std::filesystem::path(summary.files.front()).filename().c_str(), clock_text(summary.seconds()).c_str(), text("srf.report.messages_2", whole(summary.total).c_str()).c_str(),
              text("srf.report.topics_2", summary.topics.size()).c_str(), human_bytes(static_cast<double>(summary.file_bytes)).c_str(), report.verdict.c_str());
  std::fputs(report_text(report).c_str(), stdout);
  if (output.empty()) return 0;
  std::ofstream file(output);
  file << report_html(summary, report);
  file.close();
  if (!file) throw srf_engine::i18n::Error("srf.common.cannot_write_is_the_disk", output.c_str());
  std::fputs(srf_engine::i18n::text("srf.report.report_written", output.c_str()).c_str(), stdout);
  return 0;
}

}  // namespace srf::cli
