#pragma once
#include <map>
#include <set>
#include <vector>
#include <iosfwd>
#include <string>
#include "CommonTypes.h"
#include "Currency.h"

// Stores one MNB-published HUF exchange rate per (currency, date), pre-divided by 100 the same
// way EXCHANGE_RATES is (see Currency.cpp) so GetRate() can be multiplied directly against a
// cents-scaled Money amount. AddRate()/GetTable() work in the natural (per-1-unit) scale instead,
// matching Currency::SetExchangeRate()/GetExcahngeRate().
//
// Each rate also records how often MNB confirmed it: a fetched rate starts unsettled (1); asked
// again on a later day (RecheckDates(), a month on) and answered the same, it is settled (2+) and
// never asked about again. MNB's web service is plain HTTP, so one answer alone isn't trusted.
class ExchangeRateHistory {
	std::map<uint16_t, double> m_rates[Currency_Count];
public:
	struct Check {
		uint8_t confirmations = 1; // 2+: settled
		uint16_t checked_on = 0;   // when MNB last answered for it (0: unknown - before checks existed)
	};
	static constexpr uint8_t SETTLED = 2;
	static constexpr int RECHECK_AFTER_DAYS = 30;
	// Sanity limits on a fetched rate (HUF per unit): a plausible range; a spike - more than
	// MAX_MOVE away from both trusted neighbours (within SANITY_WINDOW_DAYS) while they agree -
	// or, with a neighbour on one side only, a move of more than MAX_SHIFT. Lasting moves pass
	// (CHF rose 20% overnight on 2015-01-15).
	static constexpr double MIN_RATE = 1., MAX_RATE = 2000., MAX_MOVE = 0.08, MAX_SHIFT = 0.3;
	static constexpr int SANITY_WINDOW_DAYS = 10;
private:
	std::map<uint16_t, Check> m_checks[Currency_Count]; // same keys as m_rates
public:
	bool HasRate(CurrencyType type, uint16_t date) const;
	// Exact date if cached, else the nearest earlier cached date (last published rate carries
	// forward over weekends/holidays), else the static default from Currency::GetExcahngeRate().
	double GetRate(CurrencyType type, uint16_t date) const;
	void AddRate(CurrencyType type, uint16_t date, double natural_rate);
	Check GetCheck(CurrencyType type, uint16_t date) const;
	void SetCheck(CurrencyType type, uint16_t date, Check check);
	// Takes MNB's answer `fetched` (received `today`): a new rate is stored unsettled, the same
	// rate on a later day counts as a confirmation, a different one replaces an unsettled rate but
	// not a settled one (noted). Refuses the whole answer - changing nothing, false - if any rate
	// in it fails the sanity check (the limits above; neighbours are the answer's own rates and
	// settled stored ones).
	// `notes`: what was refused or disputed, for the log.
	bool Merge(const ExchangeRateHistory& fetched, uint16_t today, std::vector<std::string>& notes);
	// The dates of unsettled rates last checked RECHECK_AFTER_DAYS or more before `today`.
	std::set<uint16_t> RecheckDates(uint16_t today) const;
	// True if some currency has a rate on `date` or in the LOOKBACK_DAYS before it.
	bool HasRateNear(uint16_t date) const;
	// True if some currency has a rate on exactly `date`.
	bool HasRateOn(uint16_t date) const;
	std::vector<uint16_t> FindMissingDates(CurrencyType type, uint16_t min_date, uint16_t max_date) const;
	// Keeps, per currency, only the rate each of 'dates' is looked up with - its own, or for a day
	// MNB publishes nothing on (a weekend, a bank holiday) the latest one before it, i.e. Friday's
	// for a Saturday - and discards the rest. Returns how many rates were discarded, for logging.
	// What GetRate() returns for any of 'dates' is unchanged by this.
	size_t KeepRatesFor(const std::set<uint16_t>& dates);
	// 'dates' plus the LOOKBACK_DAYS days before each: what to ask MNB for so that
	// KeepRatesFor() finds the right earlier rate for a weekend or holiday (Friday's for a
	// Saturday, and the last one before a long Christmas break).
	static constexpr int LOOKBACK_DAYS = 7;
	static std::set<uint16_t> WithLookback(const std::set<uint16_t>& dates);
	// True if both hold the same rates (stored scale, ignoring last-bit differences) and checks.
	bool SameRatesAs(const ExchangeRateHistory& other) const;
	StringTable GetTable(CurrencyType type) const;
	// Storage access (SqliteStore): rates in their stored (pre-divided by 100) scale, so a
	// save/load round trip is exact - unlike AddRate()/GetTable(), which use the natural scale.
	template <class Fn>
	void ForEachStoredRate(Fn&& fn) const {
		for (int c = 0; c < Currency_Count; ++c) {
			for (const auto& pair : m_rates[c]) {
				fn(static_cast<CurrencyType>(c), pair.first, pair.second);
			}
		}
	}
	void SetStoredRate(CurrencyType type, uint16_t date, double stored_rate) { m_rates[type][date] = stored_rate; }
	template <class Fn>
	void ForEachCheck(Fn&& fn) const {
		for (int c = 0; c < Currency_Count; ++c) {
			for (const auto& pair : m_checks[c]) {
				fn(static_cast<CurrencyType>(c), pair.first, pair.second);
			}
		}
	}
	void StreamOut(std::ostream& out) const;
	void StreamIn(std::istream& in);
};
