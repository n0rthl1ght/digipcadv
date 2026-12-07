#include "digiadv_catalog.h"

namespace digiadv {

namespace {
std::uint16_t le16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>(p[0]) |
         static_cast<std::uint16_t>(p[1]) << 8;
}
}

bool CatalogRecordView::valid() const {
  return bytes != nullptr && size > CatalogRecordLayout::relations;
}

std::uint16_t CatalogRecordView::id() const {
  return valid() && size >= CatalogRecordLayout::id16 + 2
      ? le16(bytes + CatalogRecordLayout::id16) : 0;
}

std::uint16_t CatalogRecordView::compare_value() const {
  return valid() && size >= CatalogRecordLayout::compare16 + 2
      ? le16(bytes + CatalogRecordLayout::compare16) : 0;
}

std::uint8_t CatalogRecordView::mode() const {
  return valid() && size > CatalogRecordLayout::mode8
      ? bytes[CatalogRecordLayout::mode8] : 0;
}

std::uint8_t CatalogRecordView::relation_count() const {
  return valid() && size > CatalogRecordLayout::relation_count8
      ? bytes[CatalogRecordLayout::relation_count8] : 0;
}

bool CatalogRecordView::relation_equals(std::uint8_t index, std::uint16_t value) const {
  const std::size_t offset = CatalogRecordLayout::relations +
      static_cast<std::size_t>(index) * CatalogRecordLayout::relation_stride;
  return valid() && offset + 2 <= size && le16(bytes + offset) == value;
}

std::uint16_t RelationGridView::at(std::size_t row, std::size_t column) const {
  const std::size_t offset = row * row_stride + column * 2;
  return bytes != nullptr && row < rows && column < columns && offset + 2 <= size
      ? le16(bytes + offset) : 0;
}

std::vector<std::uint16_t> RelationGridView::nonzero() const {
  std::vector<std::uint16_t> result;
  for (std::size_t row = 0; row < rows; ++row) {
    for (std::size_t column = 0; column < columns; ++column) {
      const auto value = at(row, column);
      if (value != 0) result.push_back(value);
    }
  }
  return result;
}

} // namespace digiadv
