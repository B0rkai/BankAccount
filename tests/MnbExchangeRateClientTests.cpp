#include "gtest/gtest.h"
#include "MnbExchangeRateClient.h"
#include "ExchangeRateHistory.h"

// DownloadRates()/MnbExchangeRateFetcher call MNB for real, so only the parsing of its answer and
// FetchCancelToken are covered here. Callers are tested through the IExchangeRateFetcher seam (a
// fake fetcher - see daemon/tests/SqliteStoreTests.cpp).

namespace {

TEST(FetchCancelTokenTest, StartsNotCancelled) {
    FetchCancelToken token;
    EXPECT_FALSE(token.IsCancelled());
}

TEST(FetchCancelTokenTest, CancelSetsTheFlagForGood) {
    FetchCancelToken token;
    token.Cancel();
    EXPECT_TRUE(token.IsCancelled());
    token.Cancel();
    EXPECT_TRUE(token.IsCancelled());
}

// The shape of a real GetExchangeRates answer: the result is an escaped XML document, newest day
// first, decimal commas with a varying number of decimals.
const char* ANSWER =
    "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"
    "<GetExchangeRatesResponse xmlns=\"http://www.mnb.hu/webservices/\" xmlns:i=\"http://www.w3.org/2001/XMLSchema-instance\">"
    "<GetExchangeRatesResult>&lt;MNBExchangeRates&gt;"
    "&lt;Day date=\"2026-12-08\"&gt;&lt;Rate unit=\"1\" curr=\"CHF\"&gt;397,09000&lt;/Rate&gt;"
    "&lt;Rate unit=\"1\" curr=\"EUR\"&gt;368,57000&lt;/Rate&gt;&lt;Rate unit=\"100\" curr=\"JPY\"&gt;218,5&lt;/Rate&gt;&lt;/Day&gt;"
    "&lt;Day date=\"2026-12-04\"&gt;&lt;Rate unit=\"1\" curr=\"EUR\"&gt;369,95&lt;/Rate&gt;"
    "&lt;Rate unit=\"100\" curr=\"USD\"&gt;34006&lt;/Rate&gt;&lt;/Day&gt;"
    "&lt;Day date=\"2026-12-03\" /&gt;"
    "&lt;/MNBExchangeRates&gt;</GetExchangeRatesResult></GetExchangeRatesResponse></s:Body></s:Envelope>";

uint16_t Date(int y, int m, int d) { return (uint16_t)DMYToExcelSerialDate(d, m, y); }

TEST(MnbExchangeRatesTest, ReadsTheTrackedCurrenciesPerUnit) {
    ExchangeRateHistory history;
    size_t added = 0;
    ASSERT_TRUE(ParseMnbExchangeRates(ANSWER, history, nullptr, &added));
    EXPECT_EQ(added, 4u); // JPY isn't tracked
    EXPECT_DOUBLE_EQ(history.GetRate(EUR, Date(2026, 12, 8)), 368.57 / 100.);
    EXPECT_DOUBLE_EQ(history.GetRate(CHF, Date(2026, 12, 8)), 397.09 / 100.);
    EXPECT_DOUBLE_EQ(history.GetRate(EUR, Date(2026, 12, 4)), 369.95 / 100.);
    EXPECT_DOUBLE_EQ(history.GetRate(USD, Date(2026, 12, 4)), 340.06 / 100.); // per 100 units
    // A weekend has no rate of its own: Friday's carries over.
    EXPECT_FALSE(history.HasRate(EUR, Date(2026, 12, 6)));
    EXPECT_DOUBLE_EQ(history.GetRate(EUR, Date(2026, 12, 6)), 369.95 / 100.);
}

TEST(MnbExchangeRatesTest, KeepsOnlyTheWantedDates) {
    ExchangeRateHistory history;
    const std::set<uint16_t> wanted{ Date(2026, 12, 4) };
    size_t added = 0;
    ASSERT_TRUE(ParseMnbExchangeRates(ANSWER, history, &wanted, &added));
    EXPECT_EQ(added, 2u);
    EXPECT_FALSE(history.HasRate(EUR, Date(2026, 12, 8)));
    EXPECT_TRUE(history.HasRate(EUR, Date(2026, 12, 4)));
}

TEST(MnbExchangeRatesTest, AnEmptyRangeIsFineAFaultIsNot) {
    ExchangeRateHistory history;
    EXPECT_TRUE(ParseMnbExchangeRates("<GetExchangeRatesResult>&lt;MNBExchangeRates /&gt;</GetExchangeRatesResult>", history));
    EXPECT_FALSE(ParseMnbExchangeRates("<s:Fault><faultstring>Bad date</faultstring></s:Fault>", history));
    EXPECT_FALSE(history.HasRate(EUR, Date(2026, 12, 8)));
}

} // namespace
