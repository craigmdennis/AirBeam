#include "macos/bonjour_browse.h"

#include <gtest/gtest.h>

using AirBeamCore::macos::BonjourBrowse;

// RAOP instance names are "<hardware address>@<name>" in DNS-SD escaped form.
// Sound settings show the device name, so it must read as the user set it.
TEST(BonjourBrowseTest, DisplayNameStripsAddressAndUnescapes) {
  EXPECT_EQ(BonjourBrowse::DisplayName(
                "AABBCCDDEEFF@Living\\032Room._raop._tcp.local."),
            "Living Room");
  EXPECT_EQ(BonjourBrowse::DisplayName("ABC@Mr\\.\\\\X._raop._tcp.local."),
            "Mr.\\X");
  EXPECT_EQ(BonjourBrowse::DisplayName("NoAddress._raop._tcp.local."),
            "NoAddress");
  // UTF-8 bytes pass through unchanged.
  EXPECT_EQ(BonjourBrowse::DisplayName(
                "1A2B@Alex\xE2\x80\x99s\\032Air._raop._tcp.local."),
            "Alex\xE2\x80\x99s Air");
}
