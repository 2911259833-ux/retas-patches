// Isolated fixture probe. This translation unit is never included in the
// application package.
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "retas/score.hpp"
#include "retas/score_csv.hpp"

namespace fs = std::filesystem;

static bool numeric(const retas::ScoreCell& cell) {
  const auto end = std::find(cell.label.begin(), cell.label.end(), 0);
  return cell.marker == 1 && cell.label[0] >= '1' && cell.label[0] <= '9' &&
         std::all_of(cell.label.begin(), end,
                     [](auto b) { return b >= '0' && b <= '9'; });
}

int main(int argc, char** argv) {
  if (argc != 6 || fs::exists(argv[2]))
    return 2;
  try {
    const auto index = [](std::string_view text) {
      std::size_t number{};
      const auto result =
          std::from_chars(text.data(), text.data() + text.size(), number);
      if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
          number == 0)
        throw std::invalid_argument("Expected a positive index.");
      return number - 1;
    };
    const auto label = [](const retas::ScoreCell& value) {
      auto end = std::find(value.label.begin(), value.label.end(), 0);
      return std::string(value.label.begin(), end);
    };
    std::ifstream input(argv[1], std::ios::binary | std::ios::ate);
    const auto length = input.tellg();
    if (length < 0 || length > retas::score_max_file_bytes)
      return 2;
    retas::Bytes before(static_cast<std::size_t>(length));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(before.data()), length))
      return 2;
    const auto original = retas::decode_score(before);
    if (retas::encode_score(original) != before)
      return 3;
    auto candidate = original;
    const auto layer = index(argv[3]), frame = index(argv[4]);
    auto& row = candidate.derived_layers.at(layer).cells;
    auto& cell = row.at(frame);
    const auto replacement =
        std::find_if(row.begin(), row.end(), [&](const auto& other) {
          return numeric(other) && label(other) == argv[5];
        });
    if (!numeric(cell) || replacement == row.end() || label(cell) == argv[5])
      return 6;
    const auto prior = cell.label;
    cell.label = replacement->label;
    const auto after = retas::encode_score(candidate);
    const auto decoded = retas::decode_score(after);
    if (!(decoded == candidate) || after.size() != before.size())
      return 4;
    std::size_t differences = 0;
    for (std::size_t i = 0; i < before.size(); ++i)
      if (before[i] != after[i])
        differences++;
    if (differences == 0 || differences > 8)
      return 4;
    cell.label = prior;
    if (retas::encode_score(candidate) != before)
      return 4;
    // C++23 noreplace keeps the test from overwriting any existing SXF.
    std::ofstream output(argv[2], std::ios::binary | std::ios::noreplace);
    if (!output.write(reinterpret_cast<const char*>(after.data()),
                      after.size()))
      return 5;
    std::cout << "Frames=" << original.general.frame_count
              << " FPS=" << original.general.fps << " layer=" << layer + 1
              << " frame=" << frame + 1 << " "
              << label(original.derived_layers[layer].cells[frame]) << " -> "
              << label(decoded.derived_layers[layer].cells[frame])
              << "; changed bytes=" << differences << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
