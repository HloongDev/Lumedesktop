#include "core/account/backend.h"
#include "tests/unit/support/account_backend_fixture.h"
#include <condition_variable>
#include <cstdlib>
#include <iostream>
using namespace lume::account;
namespace {
void Expect(bool ok, const char* why) { if (!ok) { std::cerr << why << '\n'; std::exit(1); } }
template<class F> void Reject(F function, Error code, const char* why) {
    try { function(); } catch (const Failure& error) { Expect(error.code == code, why); return; }
    Expect(false, why);
}
void Unavailable(testing::FixtureTransport& http, Target stage, bool value) {
    if (stage == Target::Userinfo) http.userinfoUnavailable = value;
    if (stage == Target::Device) http.deviceUnavailable = value;
    if (stage == Target::ProfileRead) http.profileUnavailable = value;
}
// A rendezvous proves overlap without comparing scheduler-dependent times.
class ColdStart final : public ITransport {
public:
    bool SupportsConcurrentGet() const noexcept override { return true; }
    HttpResponse Send(const HttpRequest& request, const Cancellation& cancel) override {
        if (request.target == Target::Discovery || request.target == Target::Jwks) {
            Expect(request.bearer.empty() && request.body.empty() && request.method == "GET",
                "public preflight never carries a credential");
            std::unique_lock lock(mutex);
            ++entered;
            both.notify_all();
            Expect(both.wait_for(lock, std::chrono::seconds(3), [&] { return entered == 2; }),
                "both public endpoints must be in flight before either returns");
            if (request.target == Target::Discovery && stop) stop->Cancel(false);
            if (request.target == Target::Discovery && badIssuer)
                return testing::FixtureTransport::Reply({{"issuer", "https://other.example"}});
        }
        if (request.target == Target::Device || request.target == Target::ProfileRead) {
            Expect(subjectChecked && request.method == "GET" && request.bearer == "fixture-access",
                "protected reads start only for the verified identity");
            std::unique_lock lock(mutex);
            ++protectedReads;
            both.notify_all();
            Expect(both.wait_for(lock, std::chrono::seconds(3), [&] { return protectedReads == 2; }),
                "device and profile reads overlap during restore");
        }
        auto result = inner.Send(request, cancel);
        if (request.target == Target::Userinfo) subjectChecked = true;
        if (request.target == Target::Discovery || request.target == Target::Jwks) ++completed;
        if (request.target == Target::Token) Expect(completed == 2, "grant waits for both public reads");
        return result;
    }
    testing::FixtureTransport inner;
    std::mutex mutex;
    std::condition_variable both;
    unsigned entered = 0, protectedReads = 0;
    std::atomic<bool> subjectChecked{false};
    std::atomic<unsigned> completed{0};
    Cancellation* stop = nullptr;
    bool badIssuer = false;
};

// Opt in only these restart scenarios. The other rotation fixtures exercise
// clients that have just the original refresh credential on disk.
class CachedStore final : public ICredentials {
public:
    std::optional<Credentials> Load() override {
        if (locked) throw Failure(Error::Storage);
        return primary.Load();
    }
    void Save(const Credentials& value) override { primary.Save(value); access.reset(); }
    void Clear() override { primary.Clear(); access.reset(); }
    std::string DeviceId() override { return primary.DeviceId(); }
    void ReserveWallpaperDownload(std::int64_t day, std::string_view subject, unsigned limit) override {
        primary.ReserveWallpaperDownload(day, subject, limit);
    }
    void ReleaseWallpaperDownload(std::int64_t day, std::string_view subject) override {
        primary.ReleaseWallpaperDownload(day, subject);
    }
    std::optional<CachedAccess> LoadAccess(const Credentials&) override {
        if (failRead) throw Failure(Error::Storage);
        return access;
    }
    void SaveAccess(const Credentials&, const CachedAccess& value) override {
        ++cacheWrites;
        if (failWrite) throw Failure(Error::Storage);
        access = value;
    }
    testing::MemoryCredentials primary;
    std::optional<CachedAccess> access;
    int cacheWrites = 0;
    bool failRead = false, failWrite = false, locked = false;
};
struct CachedLogin {
    std::shared_ptr<testing::FixtureTransport> http = std::make_shared<testing::FixtureTransport>();
    std::shared_ptr<CachedStore> store = std::make_shared<CachedStore>();
    Clock clock = [transport = http] { return transport->now; };
    std::size_t first;
    CachedLogin(const Grant& grant, const Cancellation& cancel) {
        http->rotateRefreshTokens = true;
        Backend initial(http, store, clock);
        Expect(initial.Login(grant, cancel).vip && store->access && store->cacheWrites == 1 &&
            store->Load()->refreshToken == "fixture-refresh-R0", "verified login seeds the optional cache");
        first = http->Calls().size();
    }
};
void TestCachedRestore(const Grant& grant, const Cancellation& cancel) {
    {
        CachedLogin setup(grant, cancel);
        Backend restarted(setup.http, setup.store, setup.clock);
        setup.store->locked = true;
        Reject([&] { restarted.Restore(cancel); }, Error::Storage, "locked primary fails closed");
        Expect(!restarted.Current() && setup.http->Calls().size() == setup.first &&
            setup.store->primary.clears == 0, "no exchange or credential erasure on read failure");
        setup.store->locked = false;
        Expect(restarted.Restore(cancel).has_value(), "primary remains usable after lock is released");
    }
    {
        CachedLogin setup(grant, cancel);
        setup.http->now += 30;
        setup.http->profileVip = false;
        setup.http->displayName = "Renamed";
        setup.http->avatarUrl = "https://static.lumedesktop.com/lume-avatars/u/x.png";
        Backend restarted(setup.http, setup.store, setup.clock);
        const auto profile = restarted.Restore(cancel);
        const auto calls = setup.http->Calls();
        const auto n = setup.first;
        Expect(profile && profile->id == "fixture-user" && !profile->vip && profile->displayName == "Renamed" &&
            restarted.HasPendingAvatar(), "cached access still reads current membership and defers the avatar");
        Expect(calls.size() == n + 3 && calls[n].target == Target::Userinfo &&
            calls[n + 1].target == Target::Device && calls[n + 2].target == Target::ProfileRead &&
            calls[n + 1].headers.at("x-lume-device-id") == setup.store->DeviceId(),
            "cached restore uses exactly three protected reads including the current device");
        for (auto i = n; i < calls.size(); ++i)
            Expect(calls[i].method == "GET" && calls[i].bearer == "fixture-access" && calls[i].body.empty(),
                "cached checks use the verified bearer and never submit a grant");
        Expect(setup.store->primary.saves == 1 && setup.store->cacheWrites == 1 &&
            setup.store->access->savedAt == 1000, "restarts do not rotate or renew the access cache");
    }
    for (const auto stage : {Target::Userinfo, Target::Device, Target::ProfileRead}) {
        CachedLogin setup(grant, cancel);
        setup.http->wrongSubject = stage == Target::Userinfo;
        setup.http->deviceInactive = stage == Target::Device;
        setup.http->wrongAccount = stage == Target::ProfileRead;
        Backend restarted(setup.http, setup.store, setup.clock);
        Reject([&] { restarted.Restore(cancel); }, stage == Target::Device ? Error::DeviceInactive : Error::InvalidToken,
            "cached access cannot survive identity substitution or device eviction");
        Expect(!restarted.SignedIn() && !restarted.Current() && !setup.store->Load() && !setup.store->access &&
            setup.http->tokenRequests == 1, "definitive rejection clears both stores without a refresh fallback");
    }
    for (const bool persistent : {false, true}) {
        CachedLogin setup(grant, cancel);
        if (persistent) setup.http->profileHttpStatus = 401;
        else setup.http->rejectProfileOnce = true;
        Backend restarted(setup.http, setup.store, setup.clock);
        if (persistent) {
            Reject([&] { restarted.Restore(cancel); }, Error::Service, "second protected 401 cannot loop");
            Expect(!restarted.SignedIn() && !setup.store->access, "failed revalidation never caches an unverified profile");
        } else {
            Expect(restarted.Restore(cancel).has_value() && setup.store->cacheWrites == 2,
                "an early 401 retries with a fully verified fresh grant");
        }
        Expect(setup.http->tokenRequests == 2 && setup.http->rejectedRefreshReuses == 0 &&
            setup.store->Load()->refreshToken == "fixture-refresh-R1" && setup.http->deviceChecks == 2 &&
            setup.http->profileReads == 3, "early expiry rotates once and rechecks device and profile");
    }
    for (const auto now : {999, 4540, 4600, 5000}) {
        CachedLogin setup(grant, cancel);
        setup.http->now = now;
        if (now == 5000) setup.store->access->expiresAt = 9000; // Old cache, long-lived token.
        Backend restarted(setup.http, setup.store, setup.clock);
        Expect(restarted.Restore(cancel).has_value() && setup.http->tokenRequests == 2 &&
            setup.http->Calls().at(setup.first).target == Target::Discovery &&
            setup.store->Load()->refreshToken == "fixture-refresh-R1",
            "clock rollback, expiry margin, expiry and excessive age skip cached access before sending it");
    }
    {
        CachedLogin setup(grant, cancel);
        setup.store->failRead = setup.store->failWrite = true;
        Backend restarted(setup.http, setup.store, setup.clock);
        Expect(restarted.Restore(cancel).has_value() && restarted.SignedIn() && setup.http->tokenRequests == 2 &&
            setup.store->cacheWrites == 2 && !setup.store->access && setup.store->primary.clears == 0 &&
            setup.store->Load()->refreshToken == "fixture-refresh-R1",
            "optional cache I/O errors cannot prevent a verified restore or lose its rotated credential");
    }
}
}
int main() {
    const Grant grant{"fixture-code", "fixture-nonce", "fixture-verifier"};
    Cancellation cancel;
    TestCachedRestore(grant, cancel);
    for (const bool revoked : {true, false}) {
        auto http = std::make_shared<ColdStart>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        store->Save({"fixture-refresh", "fixture-user", "fixture-nonce"});
        http->inner.deviceInactive = revoked;
        http->inner.holdProfileRead = revoked;
        http->inner.wrongSubject = !revoked;
        Backend backend(http, store, [] { return 1000; });
        Reject([&] { backend.Restore(cancel); }, revoked ? Error::DeviceInactive : Error::InvalidToken,
            "failed identity or device must abort the restore");
        Expect(!backend.SignedIn() && !store->Load() && !cancel.Cancelled() &&
            http->protectedReads == (revoked ? 2u : 0u),
            "eviction stops the outstanding read, wrong subject starts neither read");
    }
    for (const auto result : {Error::None, Error::Service, Error::InvalidResponse, Error::Cancelled}) {
        auto http = std::make_shared<ColdStart>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        store->Save({"fixture-refresh", "fixture-user", "fixture-nonce"});
        Backend backend(http, store, [] { return 1000; });
        Cancellation startup;
        if (result == Error::Cancelled) http->stop = &startup;
        if (result == Error::Service) http->inner.jwksStatus = 503;
        if (result == Error::InvalidResponse) http->badIssuer = true;
        if (result == Error::None) {
            Expect(backend.Restore(startup).has_value() && http->inner.tokenRequests == 1 &&
                http->inner.deviceChecks == 1 && http->inner.profileReads == 1, "complete verified cold restore");
        } else {
            Reject([&] { backend.Restore(startup); }, result, "reject failed cold preflight");
            Expect(!backend.SignedIn() && http->inner.tokenRequests == 0 && store->saves == 1 && store->Load(),
                "failed or cancelled preflight never consumes stored refresh grant");
        }
    }
    for (const auto status : {503u, 401u, 403u}) {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        const auto requests = http->tokenRequests.load();
        const auto saves = store->saves.load();
        http->jwksStatus = status;
        Reject([&] { backend.Refresh(cancel); }, Error::Service, "JWKS outage reports service error");
        Expect(http->tokenRequests == requests && store->saves == saves &&
            store->Load()->refreshToken == "fixture-refresh-R0" && backend.SignedIn(),
            "JWKS outage must be detected before consuming R0 at the token endpoint");
        http->jwksStatus = 200;
        Backend restarted(http, store, [] { return 1000; });
        Expect(restarted.Restore(cancel).has_value() && store->Load()->refreshToken == "fixture-refresh-R1" &&
            http->rejectedRefreshReuses == 0, "restart retries still-valid R0 after preflight JWKS recovery");
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        http->jwksUnavailableAfterRefresh = true;
        const auto first = http->Calls().size();
        Expect(backend.Refresh(cancel).id == "fixture-user" && store->Load()->refreshToken == "fixture-refresh-R1",
            "JWKS outage starting during token response cannot discard a verified rotation");
        const auto calls = http->Calls();
        bool keyBeforeToken = false, tokenSeen = false;
        for (auto i = first; i < calls.size(); ++i) {
            if (calls[i].target == Target::Jwks) {
                Expect(!tokenSeen, "no fallible JWKS network lookup after rotation");
                keyBeforeToken = true;
            }
            if (calls[i].target == Target::Token) { Expect(keyBeforeToken, "JWKS precedes refresh POST"); tokenSeen = true; }
        }
        Expect(tokenSeen, "rotation really used token endpoint");
        const auto requests = http->tokenRequests.load();
        Reject([&] { backend.Refresh(cancel); }, Error::Service, "subsequent refresh waits for JWKS recovery");
        Expect(http->tokenRequests == requests && store->Load()->refreshToken == "fixture-refresh-R1",
            "subsequent preflight outage leaves R1 usable");
        http->jwksUnavailableAfterRefresh = false; http->jwksStatus = 200;
        Backend restarted(http, store, [] { return 1000; });
        Expect(restarted.Restore(cancel).has_value() && store->Load()->refreshToken == "fixture-refresh-R2" &&
            http->rejectedRefreshReuses == 0, "R1 restores after a JWKS outage with no revoked token reuse");
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        const auto saves = store->saves.load();
        http->invalidRefreshIssuer = true;
        Reject([&] { backend.Refresh(cancel); }, Error::InvalidToken, "signed refresh with wrong issuer fails validation");
        Expect(store->saves == saves && !store->Load() && !backend.SignedIn(),
            "rotation is not persisted before JWT signature and identity validation");
    }
    for (const auto stage : {Target::Userinfo, Target::Device, Target::ProfileRead}) {
        for (const auto omitId : {false, true}) for (const auto restart : {false, true}) {
            auto http = std::make_shared<testing::FixtureTransport>();
            auto store = std::make_shared<testing::MemoryCredentials>();
            http->rotateRefreshTokens = true; http->omitRefreshId = omitId;
            Backend backend(http, store, [] { return 1000; });
            const auto profile = backend.Login(grant, cancel);
            Expect(store->Load()->refreshToken == "fixture-refresh-R0", "fixture initial R0");
            Unavailable(*http, stage, true);
            Reject([&] { backend.Refresh(cancel); }, Error::Service, "post-rotation 503 is a service error");
            Expect(store->Load() && store->Load()->refreshToken == "fixture-refresh-R1",
                "validated R1 must survive a later userinfo/device/profile 503");
            Expect(backend.Current() && backend.Current()->id == profile.id, "503 retains last confirmed public profile");
            Unavailable(*http, stage, false);
            if (restart) {
                Backend restarted(http, store, [] { return 1000; });
                Expect(restarted.Restore(cancel).has_value(), "restart restores with R1, not revoked R0");
            } else {
                Expect(backend.Refresh(cancel).id == profile.id, "same worker retries using R1, not revoked R0");
            }
            Expect(store->Load()->refreshToken == "fixture-refresh-R2" && http->rejectedRefreshReuses == 0,
                "strict rotating fixture rejects any reuse; R1 advances to R2");
        }
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend initial(http, store, [] { return 1000; });
        initial.Login(grant, cancel);
        Backend restoring(http, store, [] { return 1000; });
        http->profileUnavailable = true;
        Reject([&] { restoring.Restore(cancel); }, Error::Service, "restore can fail after rotating R0");
        Expect(store->Load()->refreshToken == "fixture-refresh-R1" && !restoring.SignedIn() && !restoring.Current(),
            "early private rotation is not a successful public restore");
        http->profileUnavailable = false;
        Expect(restoring.Restore(cancel).has_value() && store->Load()->refreshToken == "fixture-refresh-R2",
            "failed restore retries from the rotated credential");
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        http->deviceInactive = true;
        Reject([&] { backend.Refresh(cancel); }, Error::DeviceInactive, "inactive device still revokes rotated account");
        Expect(!store->Load() && !backend.Current(), "early credential commit must not bypass device invalidation");
        http->deviceInactive = false;
        backend.Login(grant, cancel);
        http->wrongSubject = true;
        Reject([&] { backend.Refresh(cancel); }, Error::InvalidToken, "userinfo mismatch still rejects");
        Expect(!store->Load() && !backend.Current(), "identity mismatch clears even an early committed rotation");
        http->wrongSubject = false;
        backend.Login(grant, cancel); store->failSave = true;
        Reject([&] { backend.Refresh(cancel); }, Error::Storage, "rotated credential save failure is never success");
        Expect(!store->Load() && !backend.Current(), "save failure invalidates local account");
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        const auto before = http->Calls().size();
        http->rejectDeviceOnce = true;
        backend.CheckDevice(cancel);
        Expect(backend.SignedIn() && store->Load()->refreshToken == "fixture-refresh-R1" && http->rejectedRefreshReuses == 0,
            "early access expiry refreshes once before losing login");
        const auto calls = http->Calls();
        unsigned checks = 0;
        for (auto i = before; i < calls.size(); ++i) {
            if (calls[i].target != Target::Device) continue;
            Expect(calls[i].method == "GET" && calls[i].headers.at("x-lume-device-id") == store->DeviceId(),
                "early access expiry checks the same device without registering it");
            ++checks;
        }
        Expect(checks == 2, "the rejected device GET and its verified refresh need no third device GET");
        http->deviceInactive = true;
        Reject([&] { backend.CheckDevice(cancel); }, Error::DeviceInactive,
            "the next independent probe must still check the device online");
        Expect(!backend.SignedIn() && !store->Load(), "the next probe still applies eviction");
    }
    for (bool revoked : {false, true}) {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        http->rejectDeviceOnce = true;
        http->deviceInactive = revoked;
        http->deviceHttpStatus = revoked ? 200 : 401;
        Reject([&] { backend.CheckDevice(cancel); }, revoked ? Error::DeviceInactive : Error::Service,
            "device verification failures during early refresh must reach the caller");
        Expect(http->tokenRequests == 2 && http->deviceChecks == 1, "failed refresh must not loop");
        if (revoked) {
            Expect(!backend.SignedIn() && !store->Load(), "eviction during refresh clears the rotated grant");
        } else {
            Expect(backend.SignedIn() && store->Load()->refreshToken == "fixture-refresh-R1",
                "downstream 401 keeps the rotated grant for revalidation");
        }
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->subject = http->accountId = "991070cc-b62c-4c55-920e-358732c22a1e";
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        http->rejectProfileOnce = true;
        const auto updated = backend.UpdateName("New Name", cancel);
        Expect(updated.id == http->subject && updated.displayName == "New Name" && backend.SignedIn() &&
            store->Load()->refreshToken == "fixture-refresh-R1" && store->clears == 0,
            "the profile retry keeps the same verified UUID across credential replacement");
    }
    for (const auto status : {401u, 403u}) {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        http->tokenHttpStatus = status;
        Reject([&] { backend.Refresh(cancel); }, Error::Service, "a gateway status during refresh is recoverable");
        Expect(backend.SignedIn() && store->Load()->refreshToken == "fixture-refresh-R0" && store->clears == 0,
            "the gateway did not revoke the local grant");
        http->tokenHttpStatus = 200;
        http->invalidGrant = true;
        Reject([&] { backend.Refresh(cancel); }, Error::AuthRequired, "issuer explicitly rejects the refresh grant");
        Expect(!backend.SignedIn() && !store->Load() && store->clears == 1,
            "authoritative rejection still deletes the credential");
    }
    for (const auto stage : {Target::Userinfo, Target::Device, Target::ProfileRead}) {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        auto& status = stage == Target::Userinfo ? http->userinfoHttpStatus :
            stage == Target::Device ? http->deviceHttpStatus : http->profileHttpStatus;
        status = 401;
        Reject([&] { backend.Refresh(cancel); }, Error::Service, "protected 401 after refreshing reports a service failure");
        Expect(backend.SignedIn() && store->Load()->refreshToken == "fixture-refresh-R1" && store->clears == 0,
            "the new durable token and last confirmed profile survive a downstream 401");
        // While verification fails, a profile mutation must stop before POST.
        Reject([&] { backend.UpdateName("Pending", cancel); }, Error::Service,
            "the unverified rotation cannot authorize profile writes");
        Expect(http->profileWrites == 0 && store->Load()->refreshToken == "fixture-refresh-R2",
            "revalidation retries using only the most recent refresh token");
        status = 200;
        const auto checks = http->deviceChecks.load();
        backend.CheckDevice(cancel);
        Expect(backend.SignedIn() && store->Load()->refreshToken == "fixture-refresh-R3" &&
            http->rejectedRefreshReuses == 0 && http->deviceChecks == checks + 1,
            "the next successful revalidation checks the device once and recovers without signing in again");
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->rotateRefreshTokens = true;
        http->emptyRefreshNonce = true;
        Backend backend(http, store, [] { return 1000; });
        const auto profile = backend.Login(grant, cancel);
        Expect(backend.Refresh(cancel).id == profile.id && backend.SignedIn() &&
            store->Load()->refreshToken == "fixture-refresh-R1" && store->clears == 0,
            "an empty nonce emitted by a refreshed ID token keeps the account signed in");
        Backend restarted(http, store, [] { return 1000; });
        Expect(restarted.Restore(cancel).has_value() && store->Load()->refreshToken == "fixture-refresh-R2",
            "restore after an empty-nonce rotation advances to the newest refresh token");
    }
    {
        auto http = std::make_shared<testing::FixtureTransport>();
        auto store = std::make_shared<testing::MemoryCredentials>();
        http->wrongRefreshNonce = true;
        Backend backend(http, store, [] { return 1000; });
        backend.Login(grant, cancel);
        Reject([&] { backend.Refresh(cancel); }, Error::InvalidToken,
            "a non-empty refresh nonce that differs from the sign-in nonce is still rejected");
        Expect(!backend.SignedIn() && !store->Load() && store->clears == 1,
            "a mismatched refresh nonce still clears the compromised credential");
    }
    std::cout << "refresh rotation survives downstream failure, retry and restart\n";
}
