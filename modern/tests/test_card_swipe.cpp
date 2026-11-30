#include <catch2/catch_test_macros.hpp>

#include "core/card_swipe.hh"

using vt::core::cardFromSwipe;

TEST_CASE("Magnetic stripe swipe: the card number from track 1 or track 2", "[giftcards]")
{
    CHECK(cardFromSwipe(";6012345678901234?") == "6012345678901234");          // a gift card: track 2 only
    CHECK(cardFromSwipe(";6012345678901234=4912101?") == "6012345678901234");  // with its expiry and data
    CHECK(cardFromSwipe("%B6012345678901234^GIFT CARD^4912101?") == "6012345678901234");
    CHECK(cardFromSwipe("%6012345678^?") == "6012345678");
    CHECK(cardFromSwipe("  ;12345678?\n") == "12345678");
    CHECK(cardFromSwipe("012345678905").empty());   // a UPC: not a swipe
    CHECK(cardFromSwipe(";12?").empty());           // too short
    CHECK(cardFromSwipe("%BABC^X?").empty());       // letters
}
