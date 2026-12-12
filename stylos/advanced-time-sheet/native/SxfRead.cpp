#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <tuple>

#include "retas/score.hpp"
#include "retas/score_csv.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static retas::ScoreData read_score(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  const auto length = file.tellg();
  if (length < 0 || length > retas::score_max_file_bytes)
    throw std::runtime_error(
        "Cannot open SXF or file exceeds the reader limit.");
  retas::Bytes bytes(static_cast<std::size_t>(length));
  file.seekg(0);
  if (!file.read(reinterpret_cast<char*>(bytes.data()), length))
    throw std::runtime_error("Cannot read complete SXF.");
  auto score = retas::decode_score(bytes);
  if (retas::encode_score(score) != bytes)
    throw std::runtime_error(
        "This SXF cannot be represented losslessly by the upstream parser.");
  return score;
}

static int hex_value(char value) {
  if (value >= '0' && value <= '9')
    return value - '0';
  if (value >= 'A' && value <= 'F')
    return value - 'A' + 10;
  return -1;
}

static std::string encoded_label(const retas::ScoreCell& cell, bool genga) {
  if (genga && (cell.marker & 2))
    return "o";
  if (genga && (cell.marker & 4))
    return "b";
  if (cell.marker & 8)
    return "x";
  const auto end = std::find(cell.label.begin(), cell.label.end(), 0);
  if (end == cell.label.begin())
    return "-";
  static constexpr char hex[] = "0123456789ABCDEF";
  std::string result = "t";
  for (auto p = cell.label.begin(); p != end; ++p) {
    result.push_back(hex[*p >> 4]);
    result.push_back(hex[*p & 15]);
  }
  return result;
}

static bool set_label(retas::ScoreCell& cell, const std::string& before,
                      const std::string& after, bool genga) {
  if ((cell.marker & ~15u) || encoded_label(cell, genga) != before)
    return false;
  if (after == "-")
    cell.marker = 0;
  else if (after == "x")
    cell.marker = 8;
  else if (genga && after == "o")
    cell.marker = 2;
  else if (genga && after == "b")
    cell.marker = 4;
  else if (after.size() >= 3 && after.size() <= 17 && after.size() % 2 == 1 &&
           after.front() == 't')
    cell.marker = 1;
  else
    return false;
  cell.label.fill(0);
  if (cell.marker == 1) {
    for (std::size_t i = 1; i < after.size(); i += 2) {
      int high = hex_value(after[i]), low = hex_value(after[i + 1]);
      if (high < 0 || low < 0 || (high == 0 && low == 0))
        return false;
      const auto value = static_cast<std::uint8_t>(high * 16 + low);
      if (!genga && (value < '0' || value > '9' || (i == 1 && value == '0')))
        return false;
      cell.label[(i - 1) / 2] = value;
    }
  }
  return true;
}

static void resize_score(retas::ScoreData& score, int frames) {
  if (frames < 4 || frames > retas::score_max_frames)
    throw std::runtime_error("Invalid native frame count.");
  const int old_frames = score.general.frame_count;
  if (frames < old_frames) {
    // Never trim camera or Pencil content by inference. The native editor
    // owns those operations when this SXF carries page objects.
    retas::ScoreObjects objects;
    try {
      objects = retas::decode_score_objects(score.objects);
    } catch (const std::runtime_error&) {
      throw std::runtime_error("SXF page objects could not be validated.");
    }
    if (!objects.motion.empty() || !objects.pencils.empty() ||
        !objects.suffix.empty())
      throw std::runtime_error(
          "Shortening an SXF with page objects requires the Stylos editor.");
    if (std::any_of(score.voice.begin() + frames, score.voice.end(),
                    [](const auto& item) {
                      return std::any_of(item.begin(), item.end(),
                                         [](auto byte) { return byte != 0; });
                    }))
      throw std::runtime_error(
          "The removed frames contain native dialogue data.");
    score.general.current_frame =
        std::min(score.general.current_frame, frames - 1);
  }
  for (auto* bank : {&score.primary_layers, &score.derived_layers})
    for (auto& layer : *bank) {
      retas::ScoreCell blank;
      blank.suffix.resize(layer.cell_stride - 10);
      layer.cells.resize(frames, blank);
    }
  score.voice.resize(frames, retas::Bytes(score.voice_stride, 0));
  score.general.frame_count = frames;
}

static void write_staged_score(const retas::ScoreData& score,
                               const std::filesystem::path& output) {
  const auto bytes = retas::encode_score(score);
  if (!(retas::decode_score(bytes) == score))
    throw std::runtime_error("SXF stage verification failed.");
  std::ofstream file(output, std::ios::binary | std::ios::noreplace);
  if (!file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()))
    throw std::runtime_error("Cannot write a new staged SXF.");
  file.close();
  if (!file)
    throw std::runtime_error("Cannot finish the staged SXF.");
}

static int stage_layers(retas::ScoreData score,
                        const std::filesystem::path& output) {
  std::string line;
  bool changed = false;
  while (std::getline(std::cin, line)) {
    std::istringstream row(line);
    std::size_t index;
    std::string hex, trailing;
    if (!(row >> index >> hex) || (row >> trailing) ||
        index > score.primary_layers.size() ||
        score.general.layer_count >= retas::score_max_layers || hex.empty() ||
        hex.size() > 16 || hex.size() % 2)
      throw std::runtime_error("Invalid native layer insertion.");
    retas::ScoreLayer layer;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
      const int high = hex_value(hex[i]), low = hex_value(hex[i + 1]);
      if (high < 0 || low < 0 || (high == 0 && low == 0))
        throw std::runtime_error("Invalid native layer name.");
      layer.name.push_back(static_cast<std::uint8_t>(high * 16 + low));
    }
    for (const auto* bank : {&score.primary_layers, &score.derived_layers})
      if (std::any_of(bank->begin(), bank->end(), [&](const auto& existing) {
            return existing.name == layer.name;
          }))
        throw std::runtime_error("Duplicate native layer name.");
    // Match the upstream ScoreDocument insertion of a blank primary/derived
    // pair.
    layer.cells.resize(score.general.frame_count);
    score.primary_layers.insert(score.primary_layers.begin() + index, layer);
    score.derived_layers.insert(score.derived_layers.begin() + index, layer);
    ++score.general.layer_count;
    if (index <= static_cast<std::size_t>(score.general.current_layer))
      ++score.general.current_layer;
    changed = true;
  }
  if (!std::cin.eof() || !changed)
    throw std::runtime_error("Missing native layer insertion.");
  write_staged_score(score, output);
  return 0;
}

static int stage(retas::ScoreData score, const std::filesystem::path& output,
                 int fps, int frames) {
  if (fps < 0 || fps > 120)
    throw std::runtime_error("Invalid frame rate.");
  if (fps)
    score.general.fps = static_cast<std::uint16_t>(fps);
  if (frames)
    resize_score(score, frames);
  std::set<std::tuple<unsigned, std::size_t, std::size_t>> touched;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream row(line);
    unsigned bank;
    std::size_t layer, frame;
    std::string before, after, trailing;
    if (!(row >> bank >> layer >> frame >> before >> after) || bank > 1 ||
        (row >> trailing))
      throw std::runtime_error("Malformed native edit.");
    auto& layers = bank == 0 ? score.primary_layers : score.derived_layers;
    if (!touched.emplace(bank, layer, frame).second ||
        !set_label(layers.at(layer).cells.at(frame), before, after, bank == 0))
      throw std::runtime_error("Invalid, duplicate or changed animation cell.");
  }
  if (!std::cin.eof() || (touched.empty() && !fps && !frames))
    throw std::runtime_error("Missing or malformed native edits.");
  write_staged_score(score, output);
  return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  if (_setmode(_fileno(stdout), _O_BINARY) == -1)
    return 2;
  const auto write_flag = L"--stage";
  const auto layer_flag = L"--layers";
#else
int main(int argc, char** argv) {
  const auto write_flag = "--stage";
  const auto layer_flag = "--layers";
#endif
  if (argc != 2 && argc != 4 && argc != 5 && argc != 6)
    return 2;
  try {
    if (argc == 4) {
      if (std::filesystem::path(argv[1]) != layer_flag)
        return 2;
      return stage_layers(read_score(argv[2]), argv[3]);
    }
    if (argc >= 5) {
      if (std::filesystem::path(argv[1]) != write_flag)
        return 2;
      return stage(
          read_score(argv[2]), argv[3],
          std::stoi(std::filesystem::path(argv[4]).string()),
          argc == 6 ? std::stoi(std::filesystem::path(argv[5]).string()) : 0);
    }
    const auto score = read_score(argv[1]);
    const auto csv = retas::encode_score_csv_native(score);
    std::cout << score.general.fps << '\n';
    std::cout.write(reinterpret_cast<const char*>(csv.data()), csv.size());
    return std::cout ? 0 : 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
