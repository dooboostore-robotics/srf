#pragma once

#include <string>

#include "srf_engine/parameter/param_value.hpp"
#include "srf_engine/util/json.hpp"

namespace srf::cli {

// 값을 ros2 param get 의 글로 ("Boolean value is: True"). 이름으로 보아 비밀 (token · key · password · secret) 이면 값 대신 <hidden>
[[nodiscard]] std::string param_text(const std::string& name, const srf_engine::ParamValue& value);
// 명령줄의 글 (YAML 로 읽는다: true · 1.5 · [1, 2] · 글) → 지금 값과 같은 종류. 맞지 않으면 std::invalid_argument
[[nodiscard]] srf_engine::ParamValue param_value(const std::string& text, const srf_engine::ParamValue& like);

}  // namespace srf::cli
