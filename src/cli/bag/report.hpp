#pragma once

#include <string>
#include <vector>

#include "summary.hpp"

namespace srf::cli {

// 터미널과 HTML 이 같은 것을 보인다: 찾은 것 (한 줄씩) 과 표
struct ReportTable {
  struct Row {
    std::vector<std::string> cells;
    bool warn = false;
  };
  std::string title, note;
  std::vector<std::string> head;
  std::size_t texts = 1;  // 앞의 이만큼은 글 (왼쪽), 나머지는 수 (오른쪽)
  std::vector<Row> rows;
};
struct Report {
  std::string verdict;                // 결론 한 줄
  std::vector<std::string> findings;  // 볼 것: 왜 그런지까지 한 줄씩
  std::vector<ReportTable> tables;
};
Report make_report(const BagSummary& summary);
ReportTable compare(const BagSummary& a, const BagSummary& b);  // 두 녹화를 나란히
std::string report_text(const Report& report);
std::string report_html(const BagSummary& summary, const Report& report);

}  // namespace srf::cli
