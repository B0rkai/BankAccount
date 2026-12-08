#include <cmath>
#include <algorithm>
#include <iterator>
#include "ExchangeRateHistory.h"

bool ExchangeRateHistory::HasRate(CurrencyType type, uint16_t date) const {
	if (type >= Currency_Count) {
		return false;
	}
	return m_rates[type].count(date) != 0;
}

double ExchangeRateHistory::GetRate(CurrencyType type, uint16_t date) const {
	if (type >= Currency_Count) {
		return Currency::GetExcahngeRate(type) / 100.;
	}
	const std::map<uint16_t, double>& rates = m_rates[type];
	auto it = rates.upper_bound(date); // first cached date strictly after 'date'
	if (it == rates.begin()) {
		return Currency::GetExcahngeRate(type) / 100.; // nothing cached at or before this date
	}
	--it; // nearest cached date <= 'date'
	return it->second;
}

void ExchangeRateHistory::AddRate(CurrencyType type, uint16_t date, double natural_rate) {
	if (type >= Currency_Count) {
		return;
	}
	m_rates[type][date] = natural_rate / 100.;
}

ExchangeRateHistory::Check ExchangeRateHistory::GetCheck(CurrencyType type, uint16_t date) const {
	if (type >= Currency_Count) {
		return {};
	}
	auto it = m_checks[type].find(date);
	return it == m_checks[type].end() ? Check{} : it->second;
}

void ExchangeRateHistory::SetCheck(CurrencyType type, uint16_t date, Check check) {
	if (type < Currency_Count && m_rates[type].count(date)) {
		m_checks[type][date] = check;
	}
}

namespace {
bool SameRate(double a, double b) {
	return std::abs(a - b) <= 1e-9 * std::max(std::abs(a), std::abs(b));
}
std::string Describe(CurrencyType type, uint16_t date, double stored_rate) {
	return std::string(MakeCurrency(type)->GetShortName()) + " " + std::string(DateAsString(date).utf8_str()) + " "
		+ std::to_string(stored_rate * 100.);
}
} // namespace

bool ExchangeRateHistory::Merge(const ExchangeRateHistory& fetched, uint16_t today, std::vector<std::string>& notes) {
	// Sanity first: one implausible rate and the whole answer is suspect.
	bool sane = true;
	for (int c = 0; c < Currency_Count; ++c) {
		const CurrencyType type = static_cast<CurrencyType>(c);
		for (const auto& [date, rate] : fetched.m_rates[c]) {
			const double natural = rate * 100.;
			if (!(natural >= MIN_RATE && natural <= MAX_RATE)) {
				notes.push_back("refused, out of range: " + Describe(type, date, rate));
				sane = false;
				continue;
			}
			// Its trusted neighbours: the answer's own rates and settled stored ones, within the window.
			auto neighbour = [&](bool later, uint16_t& at) -> double {
				double found = 0.;
				at = 0;
				auto consider = [&](const std::map<uint16_t, double>& rates, bool settled_only) {
					for (auto it = later ? rates.upper_bound(date) : rates.lower_bound(date); ; ) {
						if (!later) {
							if (it == rates.begin()) {
								return;
							}
							--it;
						} else if (it == rates.end()) {
							return;
						}
						const int gap = later ? it->first - date : date - it->first;
						if (gap > SANITY_WINDOW_DAYS || (at && (later ? it->first >= at : it->first <= at))) {
							return;
						}
						if (!settled_only || GetCheck(type, it->first).confirmations >= SETTLED) {
							found = it->second;
							at = it->first;
							return;
						}
						if (later) {
							++it;
						}
					}
				};
				consider(fetched.m_rates[c], false);
				consider(m_rates[c], true);
				return found;
			};
			uint16_t before_date = 0, after_date = 0;
			const double before = neighbour(false, before_date), after = neighbour(true, after_date);
			auto moved = [&](double from) { return std::abs(rate / from - 1.); };
			// A spike - away from both neighbours while they agree - is an error; a lasting move
			// (the franc on 2015-01-15: +20% overnight) is history.
			const bool spike = before_date && after_date && moved(before) > MAX_MOVE && moved(after) > MAX_MOVE
				&& std::abs(before / after - 1.) <= MAX_MOVE / 2;
			const bool lone_jump = (before_date && !after_date && moved(before) > MAX_SHIFT) || (after_date && !before_date && moved(after) > MAX_SHIFT);
			if (spike || lone_jump) {
				const uint16_t ref_date = before_date ? before_date : after_date;
				notes.push_back("refused, out of line with " + Describe(type, ref_date, before_date ? before : after) + ": " + Describe(type, date, rate));
				sane = false;
			}
		}
	}
	if (!sane) {
		return false;
	}
	for (int c = 0; c < Currency_Count; ++c) {
		const CurrencyType type = static_cast<CurrencyType>(c);
		for (const auto& [date, rate] : fetched.m_rates[c]) {
			auto it = m_rates[c].find(date);
			if (it == m_rates[c].end()) {
				m_rates[c][date] = rate;
				m_checks[c][date] = Check{ 1, today };
				continue;
			}
			Check check = GetCheck(type, date);
			if (SameRate(it->second, rate)) {
				if (check.checked_on != today && check.confirmations < 255) {
					++check.confirmations; // another day's answer agrees
				}
				check.checked_on = today;
			} else if (check.confirmations >= SETTLED) {
				notes.push_back("kept the settled " + Describe(type, date, it->second) + ", MNB now says " + std::to_string(rate * 100.));
				continue;
			} else {
				notes.push_back("replaced the unsettled " + Describe(type, date, it->second) + " with " + std::to_string(rate * 100.));
				it->second = rate;
				check = Check{ 1, today };
			}
			m_checks[c][date] = check;
		}
	}
	return true;
}

std::set<uint16_t> ExchangeRateHistory::RecheckDates(uint16_t today) const {
	std::set<uint16_t> dates;
	for (int c = 0; c < Currency_Count; ++c) {
		for (const auto& [date, rate] : m_rates[c]) {
			const Check check = GetCheck(static_cast<CurrencyType>(c), date);
			if (check.confirmations < SETTLED && (int)today - (int)check.checked_on >= RECHECK_AFTER_DAYS) {
				dates.insert(date);
			}
		}
	}
	return dates;
}

bool ExchangeRateHistory::HasRateNear(uint16_t date) const {
	for (int c = 0; c < Currency_Count; ++c) {
		auto it = m_rates[c].upper_bound(date);
		if (it != m_rates[c].begin() && date - std::prev(it)->first <= LOOKBACK_DAYS) {
			return true;
		}
	}
	return false;
}

bool ExchangeRateHistory::HasRateOn(uint16_t date) const {
	for (int c = 0; c < Currency_Count; ++c) {
		if (m_rates[c].count(date)) {
			return true;
		}
	}
	return false;
}

std::vector<uint16_t> ExchangeRateHistory::FindMissingDates(CurrencyType type, uint16_t min_date, uint16_t max_date) const {
	std::vector<uint16_t> missing;
	if ((type >= Currency_Count) || (min_date > max_date)) {
		return missing;
	}
	const std::map<uint16_t, double>& rates = m_rates[type];
	uint16_t date = min_date;
	while (true) {
		// MNB never publishes a rate for Saturday/Sunday, so a weekend day is never actually
		// "missing" - GetRate()'s nearest-earlier-date fallback already covers it correctly at
		// lookup time. Without this, every account with more than a week of history would show
		// as perpetually missing rates (every weekend, forever), triggering a fresh MNB download
		// on essentially every import or explicit update regardless of whether anything new was
		// actually needed.
		if (!IsWeekend(date) && !rates.count(date)) {
			missing.push_back(date);
		}
		if (date == max_date) {
			break;
		}
		++date;
	}
	return missing;
}

size_t ExchangeRateHistory::KeepRatesFor(const std::set<uint16_t>& dates) {
	size_t removed = 0;
	for (int c = 0; c < Currency_Count; ++c) {
		std::map<uint16_t, double>& rates = m_rates[c];
		std::set<uint16_t> used; // the cached date GetRate() picks for each of 'dates'
		for (uint16_t date : dates) {
			auto it = rates.upper_bound(date);
			if (it != rates.begin()) {
				used.insert(std::prev(it)->first);
			}
		}
		for (auto it = rates.begin(); it != rates.end(); ) {
			if (used.count(it->first)) {
				++it;
			} else {
				m_checks[c].erase(it->first);
				it = rates.erase(it);
				++removed;
			}
		}
	}
	return removed;
}

std::set<uint16_t> ExchangeRateHistory::WithLookback(const std::set<uint16_t>& dates) {
	std::set<uint16_t> out;
	for (uint16_t date : dates) {
		for (int back = 0; back <= LOOKBACK_DAYS && back <= date; ++back) {
			out.insert((uint16_t)(date - back));
		}
	}
	return out;
}

bool ExchangeRateHistory::SameRatesAs(const ExchangeRateHistory& other) const {
	for (int c = 0; c < Currency_Count; ++c) {
		const std::map<uint16_t, double>& a = m_rates[c];
		const std::map<uint16_t, double>& b = other.m_rates[c];
		if (a.size() != b.size()) {
			return false;
		}
		for (auto ia = a.begin(), ib = b.begin(); ia != a.end(); ++ia, ++ib) {
			if (ia->first != ib->first || std::abs(ia->second - ib->second) > 1e-9 * std::abs(ib->second)) {
				return false;
			}
			const Check ca = GetCheck(static_cast<CurrencyType>(c), ia->first), cb = other.GetCheck(static_cast<CurrencyType>(c), ib->first);
			if (ca.confirmations != cb.confirmations || ca.checked_on != cb.checked_on) {
				return false;
			}
		}
	}
	return true;
}

StringTable ExchangeRateHistory::GetTable(CurrencyType type) const {
	StringTable table;
	table.push_back({"Date", "Rate"});
	table.insert_meta({StringTable::LEFT_ALIGNED, StringTable::RIGHT_ALIGNED});
	if (type >= Currency_Count) {
		return table;
	}
	for (const auto& pair : m_rates[type]) {
		table.push_back({DateAsString(pair.first), String::Format("%.4f", pair.second * 100.)});
	}
	return table;
}

void ExchangeRateHistory::StreamOut(std::ostream& out) const {
	for (int c = 0; c < Currency_Count; ++c) {
		out << m_rates[c].size();
		for (const auto& pair : m_rates[c]) {
			out << COMMA << pair.first << COMMA << pair.second;
		}
		out << ENDL;
	}
}

void ExchangeRateHistory::StreamIn(std::istream& in) {
	for (int c = 0; c < Currency_Count; ++c) {
		m_checks[c].clear();
		m_rates[c].clear();
		if (!in.good() || (in.peek() == std::char_traits<char>::eof())) {
			continue; // older save files predate exchange-rate history; leave this currency empty
		}
		size_t count = 0;
		in >> count;
		m_rates[c].clear();
		char dump;
		for (size_t i = 0; i < count; ++i) {
			uint16_t date;
			double rate;
			in >> dump; // comma before date
			in >> date;
			in >> dump; // comma before rate
			in >> rate;
			m_rates[c][date] = rate;
		}
		DumpChar(in); // eat endl
	}
}
