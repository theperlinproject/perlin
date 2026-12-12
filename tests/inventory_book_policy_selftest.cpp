#include "client/screen/screens/inventory/InventoryBookPolicy.hpp"
using perlin::ui::SupportsCraftingBook;
static_assert(SupportsCraftingBook(false, 0, -1));
static_assert(!SupportsCraftingBook(true, 0, -1));
static_assert(!SupportsCraftingBook(false, 3, -1));
static_assert(!SupportsCraftingBook(false, -1, 0));
static_assert(!SupportsCraftingBook(false, -1, 1));
static_assert(!SupportsCraftingBook(false, -1, 2));
static_assert(!SupportsCraftingBook(false, 0, 0));
int main() {}
