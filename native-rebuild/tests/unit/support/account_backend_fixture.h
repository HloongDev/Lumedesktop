#pragma once
#include "core/account/ports.h"
#include "tests/unit/support/account_signed_fixture.h"
#include <mutex>
#include <thread>
namespace lume::account::testing {
inline Bytes Png() { return Unbase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8_x8AAwMCAO-aXx8AAAAASUVORK5CYII"); }
class MemoryCredentials final : public ICredentials {
public:
    std::optional<Credentials> Load() override { std::lock_guard lock(mutex); return saved; }
    void Save(const Credentials& value) override {
        std::lock_guard lock(mutex);
        if (failSave) throw Failure(Error::Storage);
        saved = value; ++saves;
    }
    void Clear() override {
        std::lock_guard lock(mutex);
        if (failClear) throw Failure(Error::Storage);
        saved.reset(); ++clears;
    }
    std::string DeviceId() override { return "fixture-device-0123456789abcdef"; }
    void ReserveWallpaperDownload(std::int64_t day, std::string_view subject, unsigned limit) override {
        std::lock_guard lock(mutex);
        if (failSave) throw Failure(Error::Storage);
        if (day > quota.day) quota = WallpaperQuota{day, 0, {}, quota.guest};
        if (subject.empty() ? quota.guest >= limit : quota.accounts[std::string(subject)] >= limit)
            throw Failure(Error::WallpaperQuota);
        ++quota.total;
        if (subject.empty()) ++quota.guest; else ++quota.accounts[std::string(subject)];
    }
    WallpaperQuota quota;
    void ReleaseWallpaperDownload(std::int64_t day, std::string_view subject) override {
        std::lock_guard lock(mutex);if(failSave)throw Failure(Error::Storage);
        if(subject.empty()&&quota.guest)--quota.guest;
        if(day!=quota.day||!quota.total)return;
        if(!subject.empty()){const auto found=quota.accounts.find(std::string(subject));
            if(found==quota.accounts.end()||!found->second)return;
            if(!--found->second)quota.accounts.erase(found);}
        --quota.total;
    }
    std::optional<Credentials> saved;
    std::mutex mutex;
    std::atomic<bool> failSave{false}, failClear{false};
    std::atomic<int> saves{0}, clears{0};
};
class FixtureTransport final : public ITransport {
public:
    HttpResponse Send(const HttpRequest& request, const Cancellation& cancel) override {
        cancel.Check();
        {
            std::lock_guard lock(mutex); calls.push_back(request);
        }
        if (request.target == Target::Token) {
            ++tokenRequests;
            while (hold && (!cancel.Cancelled() || ignoreCancellation)) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            if (!ignoreCancellation) cancel.Check();
            if (invalidGrant) return {400, R"({"error":"invalid_grant","error_description":"SECRET"})", "application/json"};
            if (tokenHttpStatus != 200) return {tokenHttpStatus.load(), "{}", "application/json"};
            bool refresh = request.body.find("grant_type=refresh_token") != std::string::npos;
            std::string refreshToken = "fixture-refresh";
            if (rotateRefreshTokens) {
                std::lock_guard lock(mutex);
                if (refresh) {
                    if (request.body != "grant_type=refresh_token&client_id=" + std::string(ClientId) +
                        "&refresh_token=" + UrlEncode(currentRefresh)) {
                        ++rejectedRefreshReuses;
                        return {400, R"({"error":"invalid_grant"})", "application/json"};
                    }
                    ++refreshRotation;
                } else refreshRotation = 0;
                currentRefresh = "fixture-refresh-R" + std::to_string(refreshRotation);
                refreshToken = currentRefresh;
            }
            auto claims = SignedFixture::Claims(now);
            claims["sub"] = subject;
            if (refresh && invalidRefreshIssuer) claims["iss"] = "https://other.example";
            if (refresh) {
                if (wrongRefreshNonce) claims["nonce"] = "wrong-nonce";
                else if (emptyRefreshNonce) claims["nonce"] = "";
                else claims.erase("nonce");
            } else claims["nonce"] = nonce;
            Json tokens{{"access_token", "fixture-access"}, {"refresh_token", refreshToken},
                {"expires_in", 3600}, {"token_type", "Bearer"}};
            if (!refresh || !omitRefreshId) tokens["id_token"] = signing.Sign(claims);
            if (refresh && jwksUnavailableAfterRefresh) jwksStatus = 503;
            return Reply(tokens);
        }
        switch (request.target) {
        case Target::Discovery:
            return Reply({{"issuer", Issuer}, {"authorization_endpoint", std::string(Issuer) + "/login/oauth/authorize"},
                {"token_endpoint", std::string(Issuer) + "/api/login/oauth/access_token"},
                {"jwks_uri", std::string(Issuer) + "/.well-known/jwks"},
                {"userinfo_endpoint", std::string(Issuer) + "/api/userinfo"}});
        case Target::Jwks:
            if (jwksStatus != 200) return {jwksStatus.load(), "{}", "application/json"};
            return Reply(signing.jwks);
        case Target::Userinfo:
            if (userinfoUnavailable) return {503, "{}", "application/json"};
            if (userinfoHttpStatus != 200) return {userinfoHttpStatus.load(), "{}", "application/json"};
            return Reply({{"sub", wrongSubject ? "other-user" : subject}});
        case Target::Device:
            if (rejectDeviceOnce.exchange(false)) return {401, "{}", "application/json"};
            if (request.method == "GET") {
                ++deviceChecks;
                while (holdDevice && (!cancel.Cancelled() || ignoreCancellation))
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                if (!ignoreCancellation) cancel.Check();
            }
            if (deviceUnavailable) return {503, "{}", "application/json"};
            if (deviceHttpStatus != 200) return {deviceHttpStatus.load(), "{}", "application/json"};
            return Reply({{"ok", true}, {"active", !deviceInactive}});
        case Target::ProfileRead: {
            ++profileReads;
            while (holdProfileRead && !cancel.Cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            cancel.Check();
            if (profileUnavailable) return {503, "{}", "application/json"};
            if (rejectProfileOnce.exchange(false)) return {401, "{}", "application/json"};
            if (profileHttpStatus != 200) return {profileHttpStatus.load(), "{}", "application/json"};
            Json profile{{"owner", "fixture-org"}, {"name", "fixture-name"},
                {"id", wrongAccount ? "other-user" : (accountId.empty() ? subject : accountId)}, {"displayName", displayName}, {"email", email}, {"avatar", avatarUrl},
                {"tag", "vip"}, {"tags", {"vip"}},
                {"properties", {{"lume_vip", profileVip ? "true" : "false"}, {"lume_vip_expires_at", "2099-01-01T00:00:00.000Z"}}}};
            return Reply({{"status", "ok"}, {"data", profile}});
        }
        case Target::MembershipCheckout: {
            ++checkoutRequests;
            const auto payload = StrictJson(request.body);
            const bool replacing = payload.contains("replacePaymentId");
            if (request.bearer != "fixture-access" || payload.size() != (replacing ? 2u : 1u) || !payload.contains("planId") ||
                (replacing && payload["replacePaymentId"] != membershipId))
                return {403, "{}", "application/json"};
            const auto status = checkoutHttp.load();
            if (status != 409 && status != 200) return {status, "{}", "application/json"};
            if (status == 200 && !alreadyPaid) {
                membershipPlan = payload["planId"].get<std::string>();
                if (replacing) membershipId = "payment_lume_replaced_" + std::to_string(checkoutRequests.load());
            }
            const auto fen = MembershipAmountFen(membershipPlan);
            Json data{{"planId", membershipPlan}, {"amount", fen / 100}, {"amountFen", badMembershipAmount ? fen + 1 : fen},
                {"currency", "CNY"}, {"paymentId", membershipId}, {"orderId", "order_lume_fixture"},
                {"state", alreadyPaid ? "Paid" : "Created"}};
            if (status == 409) return {409, Json{{"status", "error"}, {"data", data}}.dump(), "application/json"};
            if (!alreadyPaid) data["codeUrl"] = replacing ? "weixin://wxpay/bizpayurl?pr=next" : "weixin://wxpay/bizpayurl?pr=fixture";
            return Reply({{"status", "ok"}, {"data", data}});
        }
        case Target::MembershipStatus: {
            ++checkoutStatusRequests;
            while (holdStatus && !cancel.Cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            cancel.Check();
            if (membershipStatusHttp != 200) return {membershipStatusHttp.load(), "{}", "application/json"};
            if (request.bearer != "fixture-access" || request.url.find("?paymentId=" + membershipId) == std::string::npos)
                return {403, "{}", "application/json"};
            const auto fen = MembershipAmountFen(membershipPlan);
            const auto state = membershipState.load();
            Json data{{"planId", membershipPlan}, {"amount", fen / 100}, {"amountFen", fen}, {"currency", "CNY"},
                {"paymentId", wrongMembershipPayment ? "payment_lume_different" : membershipId},
                {"state", state == 1 ? "Paid" : state == 2 ? "Timeout" : "Created"}, {"vip", state == 1}};
            return Reply({{"status", "ok"}, {"data", data}});
        }
        case Target::ProfileWrite: {
            ++profileWrites;
            auto body = StrictJson(request.body);
            if (body.contains("displayName")) displayName = body["displayName"].get<std::string>();
            if (body.contains("avatar")) avatarUrl = body["avatar"].get<std::string>();
            return Reply({{"status", "ok"}, {"data", "Affected"}});
        }
        case Target::AvatarTicket:
            return Reply({{"ok", true}, {"uploadUrl", unsafeUpload ? "https://evil.example/x?sig=x" :
                "https://fixture-123.cos.ap-shanghai.myqcloud.com/lume-avatars/u/x.png?sig=fixture"},
                {"avatarUrl", "https://static.lumedesktop.com/lume-avatars/u/x.png"}});
        case Target::AvatarPut: return {avatarPutStatus.load(), "", ""};
        case Target::AvatarGet: {
            ++avatarReads;
            while (holdAvatar && !cancel.Cancelled()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            cancel.Check();
            auto bytes = Png(); return {200, std::string(bytes.begin(), bytes.end()), "image/png"};
        }
        default: throw Failure(Error::InvalidTarget);
        }
    }
    std::vector<HttpRequest> Calls() { std::lock_guard lock(mutex); return calls; }
    static HttpResponse Reply(const Json& j) { return {200, j.dump(), "application/json"}; }
    SignedFixture signing;
    std::mutex mutex;
    std::vector<HttpRequest> calls;
    std::atomic<int> tokenRequests{0};
    std::atomic<int> rejectedRefreshReuses{0};
    std::atomic<int> deviceChecks{0}, profileReads{0}, profileWrites{0};
    std::atomic<int> checkoutRequests{0}, checkoutStatusRequests{0}, membershipState{0};
    std::atomic<unsigned> avatarPutStatus{200}, jwksStatus{200};
    std::atomic<unsigned> membershipStatusHttp{200}, checkoutHttp{200}, avatarReads{0};
    std::atomic<bool> alreadyPaid{false}, holdStatus{false}, holdAvatar{false};
    std::atomic<bool> profileVip{true}, badMembershipAmount{false}, wrongMembershipPayment{false};
    std::atomic<unsigned> tokenHttpStatus{200}, userinfoHttpStatus{200}, deviceHttpStatus{200}, profileHttpStatus{200};
    std::atomic<bool> rejectDeviceOnce{false}, rejectProfileOnce{false};
    std::atomic<bool> hold{false}, ignoreCancellation{false}, invalidGrant{false}, wrongSubject{false},
        wrongAccount{false}, deviceInactive{false}, deviceUnavailable{false}, unsafeUpload{false}, omitRefreshId{false},
        rotateRefreshTokens{false}, userinfoUnavailable{false}, profileUnavailable{false},
        emptyRefreshNonce{false}, wrongRefreshNonce{false},
        holdDevice{false}, holdProfileRead{false}, jwksUnavailableAfterRefresh{false},
        invalidRefreshIssuer{false};
    std::int64_t now = 1000;
    std::string nonce = "fixture-nonce", displayName = "Fixture User", avatarUrl, email;
    std::string subject = "fixture-user", accountId;
    std::string membershipPlan, membershipId = "payment_lume_fixture";
    unsigned refreshRotation = 0;
    std::string currentRefresh;
};
}
