#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace digiadv {

// Offsets observed in FUN_420317b8. The names intentionally describe the
// representation, not an asserted original schema.
struct CatalogRecordLayout {
  static constexpr std::size_t id16 = 0x42;
  static constexpr std::size_t compare16 = 0x44;
  static constexpr std::size_t mode8 = 0x46;
  static constexpr std::size_t relation_count8 = 0x6e;
  static constexpr std::size_t relations = 0x70;
  static constexpr std::size_t relation_stride = 8;
};

struct CatalogRecordView {
  const std::uint8_t* bytes = nullptr;
  std::size_t size = 0;

  bool valid() const;
  std::uint16_t id() const;
  std::uint16_t compare_value() const;
  std::uint8_t mode() const;
  std::uint8_t relation_count() const;
  bool relation_equals(std::uint8_t index, std::uint16_t value) const;
};

// FUN_4203175c walks 16-bit cells in rows separated by 0x60 and dispatches
// nonzero IDs. This view keeps the observed stride explicit.
struct RelationGridView {
  const std::uint8_t* bytes = nullptr;
  std::size_t size = 0;
  std::size_t rows = 0;
  std::size_t columns = 0;
  static constexpr std::size_t row_stride = 0x60;

  std::uint16_t at(std::size_t row, std::size_t column) const;
  std::vector<std::uint16_t> nonzero() const;
};

} // namespace digiadv
