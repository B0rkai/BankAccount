#pragma once
#include <atomic>
#include <functional>
#include <set>
#include <string>
#include <cstdint>

class ExchangeRateHistory;

// Cooperative cancellation for an in-flight DownloadRates() call: Cancel() from any thread, and
// the download stops before its next request.
class FetchCancelToken {
public:
    void Cancel() { m_cancelled = true; }
    bool IsCancelled() const { return m_cancelled.load(); }
private:
    std::atomic<bool> m_cancelled{ false };
};

// Asks MNB's exchange-rate web service (GetExchangeRates, SOAP over plain HTTP - MNB's firewall
// refuses SOAP over HTTPS) for the EUR/USD/GBP/CHF rates of `wanted_dates` - one request per
// calendar year they fall in - and adds those to 'history'. MNB publishes nothing on weekends and
// holidays: those dates simply get no rate (GetRate() carries the earlier one forward). Returns
// false (having logged why) on any network or parsing failure, leaving 'history' as it was -
// callers keep using the rates already cached. Synchronous; usually well under a second.
bool DownloadRates(ExchangeRateHistory& history, const std::set<uint16_t>& wanted_dates,
                   const std::function<void(const std::string&)>& report_phase = nullptr, FetchCancelToken* cancel_token = nullptr);

// Reads a GetExchangeRates SOAP answer: its result is an escaped XML document of
// <Day date="YYYY-MM-DD"><Rate unit="1" curr="EUR">368,57</Rate>...</Day> (decimal comma, per
// `unit` of the currency). Adds the tracked currencies' rates on `wanted_dates` (all if null);
// `added` counts them. False if it isn't such an answer.
bool ParseMnbExchangeRates(const std::string& soap_response, ExchangeRateHistory& history, const std::set<uint16_t>* wanted_dates = nullptr, size_t* added = nullptr);

// Injectable seam around the network fetch above, so AccountManager::UpdateExchangeRates() can
// be exercised (e.g. in a test) without ever making a real request to MNB - the domain code
// depends only on this interface, not on the download or MNB's answer format directly.
class IExchangeRateFetcher {
public:
    virtual ~IExchangeRateFetcher() = default;
    virtual bool Fetch(ExchangeRateHistory& history, const std::function<void(const std::string&)>& report_phase,
                        const std::set<uint16_t>* wanted_dates, FetchCancelToken* cancel_token) = 0;
};

// Production default: DownloadRates() above (wanted_dates is required).
class MnbExchangeRateFetcher : public IExchangeRateFetcher {
public:
    static MnbExchangeRateFetcher& Instance();
    virtual bool Fetch(ExchangeRateHistory& history, const std::function<void(const std::string&)>& report_phase,
                        const std::set<uint16_t>* wanted_dates, FetchCancelToken* cancel_token) override;
};
