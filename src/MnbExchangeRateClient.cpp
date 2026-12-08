#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include "httplib.h"

#include "MnbExchangeRateClient.h"
#include "ExchangeRateHistory.h"
#include "Currency.h"
#include "Logger.h"

namespace {

// MNB's exchange-rate web service (SOAP 1.1). Plain HTTP on purpose: over HTTPS MNB's firewall
// answers every SOAP POST with an empty 404, and the WSDL itself names this http:// address.
const char* MNB_HOST = "www.mnb.hu";
const int MNB_PORT = 80;
const char* MNB_PATH = "/arfolyamok.asmx";
const char* MNB_NS = "http://www.mnb.hu/webservices/";
const char* SOAP_ACTION = "\"http://www.mnb.hu/webservices/MNBArfolyamServiceSoap/GetExchangeRates\"";

// Currencies this app tracks history for.
const std::pair<const char*, CurrencyType> TRACKED_CURRENCIES[] = {
	{"EUR", EUR}, {"USD", USD}, {"GBP", GBP}, {"CHF", CHF}
};

std::string XmlUnescape(const std::string& in) {
	std::string out;
	out.reserve(in.size());
	for (size_t i = 0; i < in.size(); ) {
		if (in.compare(i, 4, "&lt;") == 0) { out += '<'; i += 4; }
		else if (in.compare(i, 4, "&gt;") == 0) { out += '>'; i += 4; }
		else if (in.compare(i, 6, "&quot;") == 0) { out += '"'; i += 6; }
		else if (in.compare(i, 6, "&apos;") == 0) { out += '\''; i += 6; }
		else if (in.compare(i, 5, "&amp;") == 0) { out += '&'; i += 5; }
		else { out += in[i]; ++i; }
	}
	return out;
}

// The value of attribute `name` in the tag text `tag` ("" if absent).
std::string Attribute(const std::string& tag, const char* name) {
	const std::string needle = std::string(" ") + name + "=\"";
	size_t pos = tag.find(needle);
	if (pos == std::string::npos) {
		return "";
	}
	pos += needle.size();
	const size_t end = tag.find('"', pos);
	return end == std::string::npos ? "" : tag.substr(pos, end - pos);
}

// "2026-12-08" -> its serial date, 0 if it isn't one.
uint16_t ParseIsoDate(const std::string& iso) {
	int y = 0, m = 0, d = 0;
	if (iso.size() != 10 || std::sscanf(iso.c_str(), "%4d-%2d-%2d", &y, &m, &d) != 3 || m < 1 || m > 12 || d < 1 || d > 31) {
		return 0;
	}
	const int serial = DMYToExcelSerialDate(d, m, y);
	return (serial > 0 && serial < 0xffff) ? (uint16_t)serial : 0;
}

std::string IsoDate(uint16_t serial) {
	int d = 0, m = 0, y = 0;
	ExcelSerialDateToDMY(serial, d, m, y);
	char buf[16];
	std::snprintf(buf, sizeof buf, "%04d-%02d-%02d", y, m, d);
	return buf;
}

// "368,57000" (MNB writes a decimal comma, with a varying number of decimals) -> 368.57; 0 if not a number.
double ParseRate(std::string text) {
	for (char& c : text) {
		if (c == ',') {
			c = '.';
		}
	}
	char* end = nullptr;
	const double value = std::strtod(text.c_str(), &end);
	return (end && *end == '\0' && value > 0.) ? value : 0.;
}

std::string Envelope(const std::string& start, const std::string& end) {
	std::string currencies;
	for (const auto& tracked : TRACKED_CURRENCIES) {
		currencies += (currencies.empty() ? "" : ",") + std::string(tracked.first);
	}
	return std::string("<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>")
		+ "<GetExchangeRates xmlns=\"" + MNB_NS + "\"><startDate>" + start + "</startDate><endDate>" + end
		+ "</endDate><currencyNames>" + currencies + "</currencyNames></GetExchangeRates></s:Body></s:Envelope>";
}

// One request per calendar year the wanted dates fall in, from that year's first to its last
// wanted date - a few hundred rates each, instead of every date in between.
std::vector<std::pair<uint16_t, uint16_t>> Ranges(const std::set<uint16_t>& dates) {
	std::map<int, std::pair<uint16_t, uint16_t>> by_year;
	for (uint16_t date : dates) {
		int d = 0, m = 0, y = 0;
		ExcelSerialDateToDMY(date, d, m, y);
		auto [it, inserted] = by_year.emplace(y, std::make_pair(date, date));
		if (!inserted) {
			it->second.second = date; // the set is in order
		}
	}
	std::vector<std::pair<uint16_t, uint16_t>> ranges;
	for (const auto& [year, range] : by_year) {
		ranges.push_back(range);
	}
	return ranges;
}

} // namespace

bool ParseMnbExchangeRates(const std::string& soap_response, ExchangeRateHistory& history, const std::set<uint16_t>* wanted_dates, size_t* added) {
	const std::string open = "<GetExchangeRatesResult>";
	const size_t start = soap_response.find(open);
	if (start == std::string::npos) {
		return soap_response.find("<GetExchangeRatesResult/>") != std::string::npos
			|| soap_response.find("<GetExchangeRatesResult />") != std::string::npos; // nothing published in the range
	}
	const size_t end = soap_response.find("</GetExchangeRatesResult>", start);
	if (end == std::string::npos) {
		return false;
	}
	// The result is an XML document of its own, escaped inside the SOAP one.
	const std::string doc = XmlUnescape(soap_response.substr(start + open.size(), end - start - open.size()));
	if (doc.find("<MNBExchangeRates") == std::string::npos) {
		return false;
	}
	size_t count = 0;
	size_t pos = 0;
	while ((pos = doc.find("<Day ", pos)) != std::string::npos) {
		const size_t tag_end = doc.find('>', pos);
		if (tag_end == std::string::npos) {
			break;
		}
		const std::string day_tag = doc.substr(pos, tag_end - pos);
		size_t day_end = std::string::npos;
		if (day_tag.back() != '/') {
			day_end = doc.find("</Day>", tag_end);
		}
		const uint16_t date = ParseIsoDate(Attribute(day_tag, "date"));
		if (date && day_end != std::string::npos && (!wanted_dates || wanted_dates->count(date))) {
			size_t r = tag_end;
			while ((r = doc.find("<Rate ", r)) != std::string::npos && r < day_end) {
				const size_t rate_tag_end = doc.find('>', r);
				const size_t rate_end = doc.find("</Rate>", rate_tag_end);
				if (rate_tag_end == std::string::npos || rate_end == std::string::npos || rate_end > day_end) {
					break;
				}
				const std::string rate_tag = doc.substr(r, rate_tag_end - r);
				const std::string curr = Attribute(rate_tag, "curr");
				const int unit = std::atoi(Attribute(rate_tag, "unit").c_str());
				const double rate = ParseRate(doc.substr(rate_tag_end + 1, rate_end - rate_tag_end - 1));
				for (const auto& tracked : TRACKED_CURRENCIES) {
					if (curr == tracked.first && rate > 0.) {
						history.AddRate(tracked.second, date, rate / (unit > 0 ? unit : 1));
						++count;
					}
				}
				r = rate_end;
			}
		}
		pos = day_end == std::string::npos ? tag_end : day_end;
	}
	if (added) {
		*added = count;
	}
	return true;
}

bool DownloadRates(ExchangeRateHistory& history, const std::set<uint16_t>& wanted_dates,
                   const std::function<void(const std::string&)>& report_phase, FetchCancelToken* cancel_token) {
	if (wanted_dates.empty()) {
		return true;
	}
	if (report_phase) {
		report_phase("Asking MNB for exchange rates...");
	}
	const auto t_start = std::chrono::steady_clock::now();
	try {
		httplib::Client client(MNB_HOST, MNB_PORT);
		client.set_connection_timeout(10, 0);
		client.set_read_timeout(20, 0);
		const httplib::Headers headers{ { "SOAPAction", SOAP_ACTION } };
		// Into a copy: a failure part-way leaves `history` as it was.
		ExchangeRateHistory fetched = history;
		size_t total = 0;
		for (const auto& [first, last] : Ranges(wanted_dates)) {
			if (cancel_token && cancel_token->IsCancelled()) {
				LogWarn() << "MNB fetch: cancelled";
				return false;
			}
			const std::string start = IsoDate(first), end = IsoDate(last);
			auto result = client.Post(MNB_PATH, headers, Envelope(start, end), "text/xml; charset=utf-8");
			if (!result) {
				LogError() << "MNB fetch: request failed (" << httplib::to_string(result.error()) << ")";
				return false;
			}
			if (result->status != 200) {
				LogError() << "MNB fetch: HTTP status " << result->status << " for " << start << ".." << end;
				return false;
			}
			size_t added = 0;
			if (!ParseMnbExchangeRates(result->body, fetched, &wanted_dates, &added)) {
				LogError() << "MNB fetch: unexpected answer for " << start << ".." << end << ": " << result->body.substr(0, 200);
				return false;
			}
			total += added;
		}
		history = fetched;
		LogInfo() << "MNB fetch: " << total << " rate(s) in "
			<< std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_start).count() << " ms";
		return true;
	} catch (const std::exception& e) {
		LogError() << "MNB fetch: unexpected error: " << e.what();
	} catch (...) {
		LogError() << "MNB fetch: unexpected error";
	}
	return false;
}

MnbExchangeRateFetcher& MnbExchangeRateFetcher::Instance() {
	static MnbExchangeRateFetcher instance;
	return instance;
}

bool MnbExchangeRateFetcher::Fetch(ExchangeRateHistory& history, const std::function<void(const std::string&)>& report_phase,
                                    const std::set<uint16_t>* wanted_dates, FetchCancelToken* cancel_token) {
	return wanted_dates ? DownloadRates(history, *wanted_dates, report_phase, cancel_token) : false;
}
