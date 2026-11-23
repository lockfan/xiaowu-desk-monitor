#pragma once

#include <cstddef>

constexpr size_t DAILY_QUOTE_CATALOG_COUNT = 365;

struct DailyQuoteCatalogEntry {
    const char *zh;
    const char *en;
    const char *author_zh;
    const char *author_en;
};

const DailyQuoteCatalogEntry *daily_quote_catalog_at(size_t index);
