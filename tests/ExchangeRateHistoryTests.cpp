#include "gtest/gtest.h"
#include "ExchangeRateHistory.h"
#include <sstream>
#include <set>
#include <string>
#include <vector>

namespace {

uint16_t Date(int day, int month, int year) {
    return (uint16_t)DMYToExcelSerialDate(day, month, year);
}

TEST(ExchangeRateHistoryTest, HasRateIsFalseUntilAdded) {
    ExchangeRateHistory hist;
    uint16_t date = Date(2, 1, 2024); // a Tuesday - not a weekend

    EXPECT_FALSE(hist.HasRate(EUR, date));
    hist.AddRate(EUR, date, 406.47);
    EXPECT_TRUE(hist.HasRate(EUR, date));
}

TEST(ExchangeRateHistoryTest, HasRateIsFalseForOutOfRangeCurrencyType) {
    ExchangeRateHistory hist;
    EXPECT_FALSE(hist.HasRate((CurrencyType)99, Date(2, 1, 2024)));
}

TEST(ExchangeRateHistoryTest, GetRateReturnsExactMatchScaledByOneHundred) {
    ExchangeRateHistory hist;
    uint16_t date = Date(2, 1, 2024);
    hist.AddRate(EUR, date, 406.47); // natural scale in, /100 scale out

    EXPECT_DOUBLE_EQ(hist.GetRate(EUR, date), 4.0647);
}

TEST(ExchangeRateHistoryTest, GetRateCarriesForwardTheNearestEarlierDate) {
    ExchangeRateHistory hist;
    uint16_t friday = Date(5, 1, 2024);
    hist.AddRate(EUR, friday, 400.0);

    // Saturday/Sunday have no published rate - GetRate() should carry Friday's rate forward
    // rather than falling back to the static default.
    uint16_t sunday = Date(7, 1, 2024);
    EXPECT_DOUBLE_EQ(hist.GetRate(EUR, sunday), 4.0);
}

TEST(ExchangeRateHistoryTest, GetRateFallsBackToStaticDefaultWhenNothingCachedBeforeDate) {
    // Save/restore the static default - EXCHANGE_RATES is process-global shared state (see
    // CurrencyTests.cpp's CurrencyExchangeRateTest.SetAndGetRoundTrips for the same concern).
    double original = Currency::GetExcahngeRate(EUR);
    Currency::SetExchangeRate(EUR, 111.0);

    ExchangeRateHistory hist; // nothing added at all
    EXPECT_DOUBLE_EQ(hist.GetRate(EUR, Date(2, 1, 2024)), 1.11);

    Currency::SetExchangeRate(EUR, original);
}

TEST(ExchangeRateHistoryTest, GetRateOutOfRangeCurrencyTypeUsesStaticDefault) {
    EXPECT_DOUBLE_EQ(ExchangeRateHistory().GetRate((CurrencyType)99, Date(2, 1, 2024)),
                      Currency::GetExcahngeRate((CurrencyType)99) / 100.);
}

TEST(ExchangeRateHistoryTest, FindMissingDatesExcludesWeekendsAndCachedDates) {
    ExchangeRateHistory hist;
    // Mon 1 Jan .. Sun 7 Jan 2024: Mon-Fri are weekdays, Sat/Sun are the weekend.
    uint16_t monday = Date(1, 1, 2024);
    uint16_t sunday = Date(7, 1, 2024);
    uint16_t wednesday = Date(3, 1, 2024);
    hist.AddRate(EUR, wednesday, 400.0); // Wednesday is already cached - not "missing"

    std::vector<uint16_t> missing = hist.FindMissingDates(EUR, monday, sunday);

    // Expect Mon, Tue, Thu, Fri (4 weekdays) - Wednesday is cached, Sat/Sun are weekend.
    EXPECT_EQ(missing.size(), 4u);
    for (uint16_t d : missing) {
        EXPECT_NE(d, wednesday);
        EXPECT_FALSE(IsWeekend(d));
    }
}

TEST(ExchangeRateHistoryTest, FindMissingDatesEmptyWhenMinAfterMax) {
    ExchangeRateHistory hist;
    EXPECT_TRUE(hist.FindMissingDates(EUR, Date(7, 1, 2024), Date(1, 1, 2024)).empty());
}

TEST(ExchangeRateHistoryTest, KeepRatesForRemovesUnusedRatesAndReportsCount) {
    ExchangeRateHistory hist;
    uint16_t keep = Date(2, 1, 2024);
    uint16_t drop = Date(3, 1, 2024);
    hist.AddRate(EUR, keep, 400.0);
    hist.AddRate(EUR, drop, 410.0);

    size_t removed = hist.KeepRatesFor({keep});

    EXPECT_EQ(removed, 1u);
    EXPECT_TRUE(hist.HasRate(EUR, keep));
    EXPECT_FALSE(hist.HasRate(EUR, drop));
}

TEST(ExchangeRateHistoryTest, KeepRatesForKeepsFridaysRateForAWeekendDate) {
    ExchangeRateHistory hist;
    uint16_t thursday = Date(4, 1, 2024), friday = Date(5, 1, 2024), saturday = Date(6, 1, 2024), monday = Date(8, 1, 2024);
    hist.AddRate(EUR, thursday, 380.0);
    hist.AddRate(EUR, friday, 390.0);
    hist.AddRate(EUR, monday, 400.0);

    EXPECT_EQ(hist.KeepRatesFor({saturday, monday}), 1u);
    EXPECT_FALSE(hist.HasRate(EUR, thursday));
    EXPECT_TRUE(hist.HasRate(EUR, friday));
    EXPECT_DOUBLE_EQ(hist.GetRate(EUR, saturday), 3.90);
}

TEST(ExchangeRateHistoryTest, GetTableHasDateAndRateColumnsWithRateRightAligned) {
    ExchangeRateHistory hist;
    hist.AddRate(EUR, Date(2, 1, 2024), 406.47);

    StringTable table = hist.GetTable(EUR);

    ASSERT_EQ(table.size(), 2u); // header + one rate
    EXPECT_EQ(table[0][0], "Date");
    EXPECT_EQ(table[0][1], "Rate");
    EXPECT_EQ(table.GetMetaData(1), StringTable::RIGHT_ALIGNED);
    EXPECT_EQ(table[1][0], "2024.01.02");
    EXPECT_EQ(table[1][1], "406.4700");
}

TEST(ExchangeRateHistoryTest, StreamRoundTripPreservesRatesAcrossCurrencies) {
    ExchangeRateHistory hist;
    uint16_t d1 = Date(2, 1, 2024);
    uint16_t d2 = Date(3, 1, 2024);
    hist.AddRate(EUR, d1, 406.47);
    hist.AddRate(USD, d2, 386.11);

    std::stringstream buffer;
    hist.StreamOut(buffer);

    ExchangeRateHistory reloaded;
    reloaded.StreamIn(buffer);

    EXPECT_DOUBLE_EQ(reloaded.GetRate(EUR, d1), hist.GetRate(EUR, d1));
    EXPECT_DOUBLE_EQ(reloaded.GetRate(USD, d2), hist.GetRate(USD, d2));
}

TEST(ExchangeRateHistoryTest, StreamInFromExhaustedStreamLeavesHistoryEmpty) {
    // Older save files predate exchange-rate history entirely - StreamIn() must tolerate having
    // nothing left to read rather than throwing/crashing.
    std::stringstream empty;
    ExchangeRateHistory hist;
    hist.AddRate(EUR, Date(2, 1, 2024), 406.47); // pre-existing data should be cleared, not kept

    hist.StreamIn(empty);

    EXPECT_FALSE(hist.HasRate(EUR, Date(2, 1, 2024)));
}

// MNB's answer with one EUR rate per given date.
ExchangeRateHistory Answer(std::initializer_list<std::pair<uint16_t, double>> rates) {
    ExchangeRateHistory answer;
    for (const auto& [date, rate] : rates) {
        answer.AddRate(EUR, date, rate);
    }
    return answer;
}

TEST(ExchangeRateChecksTest, ARateSettlesWhenALaterAnswerAgrees) {
    const uint16_t tue = Date(1, 12, 2026);
    ExchangeRateHistory hist;
    std::vector<std::string> notes;
    ASSERT_TRUE(hist.Merge(Answer({ { tue, 370.5 } }), tue + 1, notes));
    EXPECT_EQ(hist.GetCheck(EUR, tue).confirmations, 1);
    EXPECT_EQ(hist.GetCheck(EUR, tue).checked_on, tue + 1);
    // The same day again proves nothing new.
    ASSERT_TRUE(hist.Merge(Answer({ { tue, 370.5 } }), tue + 1, notes));
    EXPECT_EQ(hist.GetCheck(EUR, tue).confirmations, 1);
    // Due for a re-check a month on, not before.
    EXPECT_TRUE(hist.RecheckDates(tue + 30).empty());
    EXPECT_EQ(hist.RecheckDates(tue + 31), std::set<uint16_t>{ tue });
    ASSERT_TRUE(hist.Merge(Answer({ { tue, 370.5 } }), tue + 31, notes));
    EXPECT_EQ(hist.GetCheck(EUR, tue).confirmations, ExchangeRateHistory::SETTLED);
    EXPECT_TRUE(hist.RecheckDates(tue + 400).empty()); // settled: never asked again
    EXPECT_TRUE(notes.empty());
}

TEST(ExchangeRateChecksTest, ADifferentAnswerReplacesAnUnsettledRateButNotASettledOne) {
    const uint16_t tue = Date(1, 12, 2026), wed = tue + 1;
    ExchangeRateHistory hist;
    std::vector<std::string> notes;
    ASSERT_TRUE(hist.Merge(Answer({ { tue, 370.5 }, { wed, 371.0 } }), wed, notes));
    ASSERT_TRUE(hist.Merge(Answer({ { tue, 370.5 } }), wed + 31, notes)); // tue settles
    ASSERT_TRUE(hist.Merge(Answer({ { tue, 372.0 }, { wed, 371.5 } }), wed + 32, notes));
    EXPECT_DOUBLE_EQ(hist.GetRate(EUR, tue), 3.705); // settled: kept
    EXPECT_DOUBLE_EQ(hist.GetRate(EUR, wed), 3.715); // unsettled: replaced, unsettled again
    EXPECT_EQ(hist.GetCheck(EUR, wed).confirmations, 1);
    EXPECT_EQ(hist.GetCheck(EUR, wed).checked_on, wed + 32);
    EXPECT_EQ(notes.size(), 2u);
}

TEST(ExchangeRateChecksTest, AnImplausibleAnswerIsRefusedWhole) {
    const uint16_t mon = Date(7, 12, 2026), tue = mon + 1, wed = mon + 2;
    ExchangeRateHistory hist;
    std::vector<std::string> notes;
    // Out of range (e.g. a rate per 100 units read as per one): nothing of the answer is taken.
    EXPECT_FALSE(hist.Merge(Answer({ { mon, 368.0 }, { tue, 36857.0 } }), wed, notes));
    EXPECT_FALSE(hist.HasRate(EUR, mon));
    EXPECT_FALSE(notes.empty());
    // A spike: one day far from both neighbours, which agree.
    EXPECT_FALSE(hist.Merge(Answer({ { mon, 368.0 }, { tue, 410.0 }, { wed, 369.0 } }), wed, notes));
    EXPECT_FALSE(hist.HasRate(EUR, mon));
    // ...also between settled stored rates.
    ASSERT_TRUE(hist.Merge(Answer({ { mon, 368.0 }, { wed, 369.0 } }), wed, notes));
    ASSERT_TRUE(hist.Merge(Answer({ { mon, 368.0 }, { wed, 369.0 } }), wed + 31, notes));
    EXPECT_FALSE(hist.Merge(Answer({ { tue, 330.0 } }), wed + 31, notes));
    EXPECT_FALSE(hist.HasRate(EUR, tue));
    // A normal day's move is fine.
    EXPECT_TRUE(hist.Merge(Answer({ { tue, 369.5 } }), wed + 31, notes));
    // With a neighbour on one side only, a jump of more than 30%.
    EXPECT_FALSE(hist.Merge(Answer({ { wed + 1, 500.0 } }), wed + 31, notes));
}

TEST(ExchangeRateChecksTest, ALastingMoveIsHistoryNotAnError) {
    // The franc on 2015-01-15: +20% overnight, and it stayed there.
    const uint16_t wed = Date(14, 1, 2015);
    ExchangeRateHistory answer;
    answer.AddRate(CHF, wed - 1, 265.9);
    answer.AddRate(CHF, wed, 266.33);
    answer.AddRate(CHF, wed + 1, 319.27);
    answer.AddRate(CHF, wed + 2, 315.0);
    ExchangeRateHistory hist;
    std::vector<std::string> notes;
    EXPECT_TRUE(hist.Merge(answer, wed + 10, notes));
    EXPECT_TRUE(notes.empty());
}

TEST(ExchangeRateChecksTest, RatesStoredBeforeChecksExistedAreDueAtOnce) {
    ExchangeRateHistory hist;
    const uint16_t tue = Date(1, 12, 2026);
    hist.SetStoredRate(EUR, tue, 3.705); // loaded without a check
    EXPECT_EQ(hist.RecheckDates(tue + 1), std::set<uint16_t>{ tue });
    std::vector<std::string> notes;
    ASSERT_TRUE(hist.Merge(Answer({ { tue, 370.5 } }), tue + 1, notes));
    EXPECT_EQ(hist.GetCheck(EUR, tue).confirmations, ExchangeRateHistory::SETTLED);
}

}
