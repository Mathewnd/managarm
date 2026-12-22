#include <netserver/wlan.hpp>
#include <helix/timer.hpp>


namespace nic::wlan {
	void Link::processScanResult_(Header &header, BssCapabilities &bssCapabilities) {
		auto scanState = scanState_.load();
		if(!scanState)
			return;

		if(!bssCapabilities.channel)
			bssCapabilities.channel = scanState->channel;
		if(!bssCapabilities.channel)
			return;

		auto bss = std::make_shared<Bss>();
		bss->address = header.addresses[2];
		bss->capabilities = bssCapabilities;

		bssCache_.putBss(bss);
	}

	async::result<void> Link::scanChannel_(std::shared_ptr<Link> self, int channel, uint64_t nsWait) {
		auto scanState = scanState_.load();
		auto stopScan = [this, &scanState](std::expected<void, Error> result) -> void {
			scanState->result = result;
			lastScanError_.store(result ? std::nullopt : std::optional{result.error()});
			state_.store(State::down);
			scanState_.store(nullptr);
			scanState->done.raise();
		};

		co_await helix::sleepFor(nsWait);

		// Get the next usable channel
		RegulatoryRules regulatoryRules;
		while(channel <= channelCount2Ghz) {
			regulatoryRules = regulatoryDatabase_.getRules(channel);
			if (capabilities_.supportsChannel(channel) && !(regulatoryRules.flags & regulatoryDisabled))
				break;

			++channel;
		}

		if (channel == channelCount2Ghz + 1) {
			stopScan({});
			co_return;
		}

		auto setChannelResult = co_await setChannel(channel);
		if (!setChannelResult) {
			stopScan(setChannelResult);
			co_return;
		}
		scanState->channel = channel;

		if (!(regulatoryRules.flags & regulatoryPassive)) {
			// TODO: send probe request
		}

		async::detach(scanChannel_(self, channel + 1, 120'000'000));
	}

	std::expected<void, Error> Link::scan() {
		auto scanState = std::make_shared<ScanState>();
		std::shared_ptr<ScanState> expectedScanState = nullptr;
		if(!scanState_.compare_exchange_strong(expectedScanState, scanState))
			return std::unexpected{Error::busy};

		State expectedState = State::down;
		if(!state_.compare_exchange_strong(expectedState, State::scanning)) {
			scanState->result = std::unexpected{Error::busy};
			scanState_.store(nullptr);
			scanState->done.raise();
			return scanState->result;
		}

		bssCache_.clear();

		async::detach(scanChannel_(self_(), 1, 0));
		return {};
	}

	async::result<std::expected<void, Error>> Link::waitForScan() {
		auto scanState = scanState_.load();
		if(!scanState) {
			if(auto error = lastScanError_.load())
				co_return std::unexpected{*error};
			co_return {};
		}

		co_await scanState->done.wait();
		co_return scanState->result;
	}

} // namespace nic::wlan
