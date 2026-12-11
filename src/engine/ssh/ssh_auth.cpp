#include "../filezilla.h"
#include "ssh_auth.h"

#include "../../include/engine_options.h"
#include "../engineprivate.h"

#include <libfilezilla/encode.hpp>

#include <algorithm>

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

struct SshUserCertificate
{
	std::string blob_;
	std::string public_key_blob_;
	std::string_view key_algorithm_;
};

namespace {

constexpr auto certificate_suffix = "-cert-v01@openssh.com"sv;

std::optional<std::string_view> read_ssh_string(std::string_view& data)
{
	if (data.size() < 4) {
		return {};
	}
	uint32_t length{};
	for (unsigned char byte : data.substr(0, 4)) {
		length = (length << 8) | byte;
	}
	if (length > data.size() - 4) {
		return {};
	}
	auto value = data.substr(4, length);
	data.remove_prefix(4 + length);
	return value;
}

std::shared_ptr<SshUserCertificate const> parse_user_certificate(std::string_view data)
{
	auto tokens = fz::strtokenizer(data, " \t\r\n"sv, true);
	auto it = tokens.begin();
	if (it == tokens.end()) {
		return {};
	}
	auto const type = *it++;
	if (it == tokens.end() || !fz::ends_with(type, certificate_suffix)) {
		return {};
	}

	// Match the algorithms supported by both OpenSSH certificates and fzssh file keys.
	constexpr std::string_view algorithms[] = {"ssh-ed25519"sv, "ssh-rsa"sv, "ecdsa-sha2-nistp256"sv, "ecdsa-sha2-nistp384"sv, "ecdsa-sha2-nistp521"sv};
	auto const algorithm = std::find(std::begin(algorithms), std::end(algorithms), type.substr(0, type.size() - certificate_suffix.size()));
	if (algorithm == std::end(algorithms)) {
		return {};
	}
	auto const key_algorithm = *algorithm;

	auto blob = fz::base64_decode_s(*it);
	std::string_view fields(blob);
	if (read_ssh_string(fields) != type || !read_ssh_string(fields)) {
		return {};
	}

	// The certificate contains the plain public key fields after its nonce.
	auto const key_fields = fields;
	if (!read_ssh_string(fields) || (key_algorithm != "ssh-ed25519"sv && !read_ssh_string(fields))) {
		return {};
	}
	constexpr auto user_certificate_type = "\0\0\0\1"sv;
	if (fields.size() < 12 || fields.substr(8, 4) != user_certificate_type) {
		return {};
	}
	std::string public_key_blob(4, '\0');
	public_key_blob.back() = static_cast<char>(key_algorithm.size());
	public_key_blob += key_algorithm;
	public_key_blob += key_fields.substr(0, key_fields.size() - fields.size());

	// Check the remaining field boundaries. The SSH server validates certificate policy and trust.
	fields.remove_prefix(12); // Serial and certificate type
	if (!read_ssh_string(fields) || !read_ssh_string(fields) || fields.size() < 16) {
		return {};
	}
	fields.remove_prefix(16); // Validity interval
	for (int i = 0; i < 5; ++i) { // Options, extensions, reserved, CA public key, and CA signature
		if (!read_ssh_string(fields)) {
			return {};
		}
	}
	if (!fields.empty()) {
		return {};
	}

	return std::make_shared<SshUserCertificate>(SshUserCertificate{std::move(blob), std::move(public_key_blob), key_algorithm});
}

class CertifiedKey final : public fz::ssh::private_key
{
public:
	CertifiedKey(std::string_view blob, std::string_view signature_algorithm, std::shared_ptr<fz::ssh::private_key_info> key)
		: key_(std::move(key)), signature_algorithm_(signature_algorithm), algorithm_(signature_algorithm)
	{
		algorithm_ += certificate_suffix;
		pub_.append(blob);
	}

	std::unique_ptr<fz::ssh::private_key> clone() const override
	{
		return std::make_unique<CertifiedKey>(pubkey_blob(), signature_algorithm_, key_);
	}

	std::string_view name() const override { return algorithm_; }

	bool sign(std::basic_string_view<uint8_t> const& data, std::string_view algorithm, fz::event_handler& handler) override
	{
		auto signer = dynamic_cast<fz::ssh::concrete_private_key*>(key_->privkey_.get());
		if (!signer || algorithm != algorithm_) {
			return false;
		}
		// The request uses the certificate algorithm, while the signature uses the underlying key algorithm.
		auto signature = signer->sign(data, signature_algorithm_);
		if (signature.empty()) {
			return false;
		}
		handler.send_event<fz::ssh::signature_event>(*this, std::move(signature));
		return true;
	}

private:
	std::shared_ptr<fz::ssh::private_key_info> key_;
	std::string_view signature_algorithm_;
	std::string algorithm_;
};

bool method_available(std::string_view const& methods, std::string_view method)
{
	for (auto m : fz::strtokenizer(methods, ","sv, true)) {
		if (m == method) {
			return true;
		}
	}
	return false;
}
}

SshAuth::SshAuth(fz::event_handler& parent, CControlSocket& controlSocket,	CServer server,
		ServerHandle handle, Credentials credentials, std::unique_ptr<fz::ssh::client> & ssh,
		SuccessHandler success, FailureHandler failure)
	: event_handler(parent, fz::child_event_handler), controlSocket_(controlSocket), server_(std::move(server))
	, handle_(std::move(handle)), credentials_(std::move(credentials)), ssh_(ssh)
	, success_(std::move(success)), failure_(std::move(failure))
{
}

SshAuth::~SshAuth()
{
	pending_request_.reset();
	remove_handler();
	agent_.reset();
}

void SshAuth::fail(int result)
{
	if (failure_) {
		failure_(result);
	}
}

bool SshAuth::load_keys()
{
	if (keys_loaded_) {
		return false;
	}

	auto names = credentials_.keyFile_;
	names += '\n';
	names += controlSocket_.GetEngine().GetOptions().get_string(OPTION_SFTP_KEYFILES);
	auto const certificate_file = server_.GetExtraParameter("ssh_certificate_file"sv);
	std::set<std::wstring> seen_names;
	for (auto k : fz::strtokenizer(names, L"\r\n"sv, true)) {
		if (!seen_names.emplace(k).second) {
			continue;
		}
		fz::buffer b;
		if (!fz::read_file(fz::to_native(k), b, 128 * 1024)) {
			log(logmsg::error, _("Could not read key file '%s'."), k);
			continue;
		}

		auto infos = fz::ssh::load_private_key_infos(b.to_view(), controlSocket_.logger(), {});
		if (infos.empty()) {
			log(logmsg::error, _("The file '%s' does not contain any private keys"), k);
			continue;
		}

		bool const explicit_certificate = !certificate_file.empty() && k == credentials_.keyFile_;
		auto const path = explicit_certificate ? certificate_file : std::wstring(k) + L"-cert.pub";
		std::shared_ptr<SshUserCertificate const> certificate;
		fz::buffer certificate_data;
		auto const result = fz::read_file(fz::to_native(path), certificate_data, 128 * 1024);
		if (result) {
			certificate = parse_user_certificate(certificate_data.to_view());
			if (!certificate) {
				log(logmsg::error, _("The file '%s' does not contain a supported OpenSSH user certificate."), path);
			}
		}
		else if (explicit_certificate || result.error_ != fz::result::nofile) {
			log(logmsg::error, _("Could not read SSH certificate file '%s'."), path);
		}

		bool matched{};
		for (auto& i : infos) {
			i.name_ = fz::to_utf8(k);
			auto info = std::make_shared<fz::ssh::private_key_info>(std::move(i));
			if (certificate && (!info->pubkey_ || info->pubkey_->pubkey_blob() == certificate->public_key_blob_)) {
				matched = true;
				if (certificate->key_algorithm_ == "ssh-rsa"sv) {
					keys_.push_back({info, certificate, "rsa-sha2-512"sv});
					keys_.push_back({info, certificate, "rsa-sha2-256"sv});
				}
				else {
					keys_.push_back({info, certificate, certificate->key_algorithm_});
				}
			}
			if (!info->pubkey_ || used_keys_.emplace(info->pubkey_->pubkey_blob()).second) {
				keys_.push_back({std::move(info), {}, {}});
			}
		}
		if (certificate && !matched) {
			log(logmsg::error, _("SSH certificate '%s' does not match the private key in '%s'."), path, k);
		}
	}

	if (!controlSocket_.GetEngine().GetOptions().get_bool(OPTION_SFTP_USE_AGENT)) {
		log(logmsg::debug_info, "Use of SSH has been disabled");
		set_keys_loaded();
		return false;
	}

	fz::ssh::agent_compatibility_flags flags{};
#ifdef USE_MAC_SANDBOX
	flags |= fz::ssh::agent_compatibility_flags::suppress_agent_connection_error;
#endif
	if (server_.GetExtraParameter("allow_agent_keys_of_unknown_type"sv) == L"1") {
		flags |= fz::ssh::agent_compatibility_flags::allow_keys_with_unknown_types;
	}
	agent_ = std::make_unique<fz::ssh::agent_connection>(controlSocket_.GetEngine().GetThreadPool(), *this, controlSocket_.logger(), flags);
	agent_->get_keys(*this);
	return true;
}

bool SshAuth::auth_with_key()
{
	if (load_keys()) {
		return true;
	}

	if (!ssh_) {
		return false;
	}

	while (!keys_.empty()) {
		method_ = "publickey"sv;

		auto const& candidate = keys_.back();
		auto const& key = *candidate.info_;
		if (candidate.certificate_) {
			if (key.pubkey_ && key.pubkey_->pubkey_blob() != candidate.certificate_->public_key_blob_) {
				keys_.pop_back();
				continue;
			}
			tried_key_ = true;
			log(logmsg::command, _("Authenticating with SSH certificate"));
			auth_with_certificate(false);
			return true;
		}

		if (key.pubkey_) {
			tried_key_ = true;
			used_keys_.emplace(key.pubkey_->pubkey_blob());
			log(logmsg::command, _("Authenticating with public key"));
			ssh_->auth_with_key(key.pubkey_);
			return true;
		}

		if (!key.privkey_) {
			ask_key_password(false);
			return true;
		}

		log(logmsg::debug_warning, _("Bad key info"));
		keys_.pop_back();
	}

	return false;
}

void SshAuth::auth_with_certificate(bool with_signature)
{
	auto const& key = keys_.back();
	std::unique_ptr<fz::ssh::private_key> identity = std::make_unique<CertifiedKey>(
		key.certificate_->blob_, key.signature_algorithm_, key.info_);
	// With no explicit algorithm, fzssh uses the identity's name in the authentication request.
	ssh_->auth_with_key(identity, with_signature);
}

void SshAuth::on_auth_requested(fz::ssh::client* ssh, std::string const& methods, bool is_continuation)
{
	if (ssh != ssh_.get()) {
		return;
	}

	controlSocket_.SetAlive();
	methods_ = methods;

	if (!is_continuation) {
		if (tried_key_ || tried_pw_ || tried_interactive_ != interactive_state::unused) {
			log(logmsg::reply, _("Authentication failed"));
			if (tried_interactive_ == interactive_state::tried && method_ == "keyboard-interactive"sv) {
				if (++retry_counter_ < 3) {
					tried_pw_ = tried_key_ = false;
					tried_interactive_ = interactive_state::unused;
					log(logmsg::debug_warning, L"Server rejected entered response. Starting over authentication from scratch."sv);
				}
			}
			else if (tried_key_ && !keys_.empty()) {
				keys_.pop_back();
				if (!keys_.empty()) {
					log(logmsg::debug_info, L"Starting over authentication with next available public key"sv);
					tried_pw_ = tried_key_ = false;
					tried_interactive_ = interactive_state::unused;
				}
			}
		}
		else {
			log(logmsg::reply, _("Authentication required"));
		}
	}
	else {
		log(logmsg::reply, _("Further authentication required"));
	}

	next_auth();
}

void SshAuth::next_auth()
{
	if (!ssh_) {
		return;
	}

	if (method_available(methods_, "publickey"sv) && !tried_key_) {
		if (auth_with_key()) {
			return;
		}
	}

	if (method_available(methods_, "password"sv) && !tried_pw_) {
		if (credentials_.logonType_ == LogonType::interactive) {
			if (!method_available(methods_, "keyboard-interactive"sv)) {
				send_async_request(std::make_unique<PasswordRequest>(server_, handle_, false));
				return;
			}
		}
		else if (!credentials_.GetPass().empty()) {
			tried_pw_ = true;
			log(logmsg::command, _("Sending password"));
			method_ = "password"sv;
			ssh_->auth_with_password(fz::to_utf8(credentials_.GetPass()));
			return;
		}
	}

	if (credentials_.logonType_ != LogonType::anonymous && method_available(methods_, "keyboard-interactive"sv) && tried_interactive_ == interactive_state::unused) {
		tried_interactive_ = interactive_state::requested;
		log(logmsg::command, _("Requesting keyboard-interactive authentication"));
		method_ = "keyboard-interactive"sv;
		ssh_->auth_keyboard_interactive();
		return;
	}

	log(logmsg::error, fztranslate("No more authentication methods available"));
	fail(FZ_REPLY_CRITICALERROR | FZ_REPLY_DISCONNECTED | FZ_REPLY_PASSWORDFAILED);
}

void SshAuth::on_auth_done(fz::ssh::client* ssh)
{
	if (ssh != ssh_.get()) {
		return;
	}

	controlSocket_.SetAlive();
	log(logmsg::reply, _("Authentication successful"));
	if (success_) {
		success_();
	}
}

void SshAuth::operator()(fz::event_base const& ev)
{
	fz::dispatch<
		fz::ssh::auth_requested_event,
		fz::ssh::auth_done_event,
		fz::ssh::auth_public_key_okay_event,
		fz::ssh::auth_signature_failure_event,
		fz::ssh::auth_keyboard_interactive_prompt_event,
		fz::ssh::auth_password_change_request_event,
		fz::ssh::available_keys_event
	>(
		ev, this,
		&SshAuth::on_auth_requested,
		&SshAuth::on_auth_done,
		&SshAuth::on_auth_pubkey_ok,
		&SshAuth::on_auth_signature_failed,
		&SshAuth::on_auth_keyboard_interactive_prompt,
		&SshAuth::on_auth_password_change_requested,
		&SshAuth::on_agent_keys
	);
}

void SshAuth::on_agent_keys(fz::ssh::agent_connection* conn, std::vector<std::unique_ptr<fz::ssh::private_key>>& keys)
{
	if (!agent_ || conn != agent_.get()) {
		return;
	}

	for (auto& k : keys) {
		if (!used_keys_.emplace(k->pubkey_blob()).second) {
			continue;
		}
		auto info = std::make_shared<fz::ssh::private_key_info>();
		info->privkey_ = std::move(k);
		info->pubkey_ = info->privkey_->pubkey();
		keys_.push_back({std::move(info), {}, {}});
	}

	set_keys_loaded();
	next_auth();
}

void SshAuth::set_keys_loaded()
{
	if (keys_loaded_) {
		return;
	}

	keys_loaded_ = true;
	used_keys_.clear();
	log(logmsg::debug_info, fztranslate("Prepared %u public key authentication option", "Prepared %u public key authentication options", keys_.size()), keys_.size());
	std::reverse(keys_.begin(), keys_.end());
}

void SshAuth::on_auth_pubkey_ok(fz::ssh::client* ssh)
{
	if (ssh != ssh_.get()) {
		return;
	}
	if (keys_.empty()) {
		fail(FZ_REPLY_INTERNALERROR | FZ_REPLY_DISCONNECTED);
		return;
	}

	auto const& key = keys_.back();
	if (!key.info_->privkey_) {
		ask_key_password(false);
		return;
	}

	if (key.certificate_) {
		if (key.info_->privkey_->pubkey_blob() != key.certificate_->public_key_blob_) {
			log(logmsg::error, _("The SSH certificate does not match the private key in '%s'."), key.info_->name_);
			on_auth_signature_failed(ssh);
			return;
		}
		auth_with_certificate(true);
	}
	else {
		ssh->auth_with_key(key.info_->privkey_, true);
	}
}

void SshAuth::ask_key_password(bool repeated)
{
	if (keys_.empty()) {
		fail(FZ_REPLY_INTERNALERROR | FZ_REPLY_DISCONNECTED);
		return;
	}

	auto req = std::make_unique<KeyfilePasswordRequest>(server_, handle_);
	req->repeated_ = repeated;

	auto const& info = *keys_.back().info_;
	if (info.pubkey_) {
		req->fingerprint_ = info.pubkey_->fingerprint();
		req->comment_ = info.pubkey_->comment_;
	}
	req->file_ = info.name_;

	send_async_request(std::move(req));
}

void SshAuth::set_password(std::string const& password)
{
	if (!ssh_) {
		return;
	}

	tried_pw_ = true;
	log(logmsg::command, _("Sending password"));
	method_ = "password"sv;
	ssh_->auth_with_password(password);
}

void SshAuth::set_keyfile_password(std::string const& password)
{
	if (keys_.empty() || keys_.back().info_->privkey_) {
		fail(FZ_REPLY_INTERNALERROR | FZ_REPLY_DISCONNECTED);
		return;
	}

	if (!ssh_) {
		return;
	}

	auto& info = *keys_.back().info_;
	auto const name = info.name_;
	bool const decrypted = info.decrypt(password, &controlSocket_.logger());
	info.name_ = name;
	if (!decrypted) {
		ask_key_password(true);
		return;
	}

	if (tried_key_) {
		on_auth_pubkey_ok(ssh_.get());
	}
	else {
		next_auth();
	}
}

void SshAuth::on_auth_signature_failed(fz::ssh::client* ssh)
{
	if (ssh != ssh_.get()) {
		return;
	}
	if (!tried_key_ || keys_.empty()) {
		fail(FZ_REPLY_INTERNALERROR | FZ_REPLY_DISCONNECTED);
		return;
	}

	keys_.pop_back();
	if (!keys_.empty()) {
		log(logmsg::debug_info, L"Starting over authentication with next available public key");
		tried_pw_ = tried_key_ = false;
		tried_interactive_ = interactive_state::unused;
	}
	next_auth();
}

bool SshAuth::interactive_prompt_asks_for_password(std::string_view prompt) const
{
	fz::rtrim(prompt, "\r\n :"sv);
	if (fz::equal_insensitive_ascii(prompt, "password"sv)) {
		return true;
	}

	return fz::equal_insensitive_ascii(prompt, fz::sprintf("password for %s:%s"sv, fz::to_utf8(server_.GetUser()), fz::to_utf8(server_.GetHost())));
}

void SshAuth::on_auth_keyboard_interactive_prompt(fz::ssh::client* ssh, std::string const& name, std::string const& instruction, std::vector<fz::ssh::keyboard_interactive_prompt>& prompts)
{
	if (ssh != ssh_.get()) {
		return;
	}
	if (tried_interactive_ == interactive_state::unused) {
		fail(FZ_REPLY_INTERNALERROR | FZ_REPLY_DISCONNECTED);
		return;
	}

	if (prompts.size() == 1 && prompts[0].prompt_ == "TOTP: "sv && ssh->peer_identification().find("_FileZillaProEnterpriseServer_"sv) != std::string::npos) {
		send_async_request(std::make_unique<OtpRequest>(server_, handle_));
		tried_interactive_ = interactive_state::tried;
		return;
	}

	if (credentials_.logonType_ != LogonType::interactive && (!credentials_.GetPass().empty()) && prompts.size() == 1 && interactive_prompt_asks_for_password(prompts[0].prompt_)) {
		if (tried_pw_) {
			log(logmsg::status, _("The server sent a single keyboard-interactive prompt named \"%s\", but we already have sent the password. Select interactive login type to force an interactive prompt."), prompts[0].prompt_);
			log(logmsg::error, fztranslate("No more authentication methods available"));
			fail(FZ_REPLY_CRITICALERROR | FZ_REPLY_DISCONNECTED | FZ_REPLY_PASSWORDFAILED);
		}
		else {
			// As this password isn't changing, don't set tried_interactive to interactive_state::tried
			tried_pw_ = true;
			log(logmsg::status, _("The server does not support password authentication, but sent a single keyboard-interactive prompt named \"%s\". Sending password as response. Select interactive login type to force an interactive prompt."), prompts[0].prompt_);
			log(logmsg::command, _("Sending password as response"));
			std::vector<std::string> responses{fz::to_utf8(credentials_.GetPass())};
			ssh->auth_keyboard_interactive_response(std::move(responses));
		}
		return;
	}

	log(logmsg::reply, fztranslate("Received %u keyboard-interactive prompt.", "Received %u keyboard-interactive prompts.", prompts.size()), prompts.size());
	auto req = std::make_unique<CInteractiveLoginNotification>(server_, handle_);
	req->name_ = name;
	req->instruction_ = instruction;
	req->prompts_ = std::move(prompts);
	send_async_request(std::move(req));
}

void SshAuth::set_interactive_responses(std::vector<std::string> const& responses)
{
	if (!ssh_) {
		return;
	}

	tried_interactive_ = interactive_state::tried;
	log(logmsg::command, L"Sending keyboard-interactive reply");
	ssh_->auth_keyboard_interactive_response(responses);
}

void SshAuth::on_auth_password_change_requested(fz::ssh::client* ssh)
{
	if (ssh != ssh_.get()) {
		return;
	}
	log(logmsg::error, L"Server requested password change. This functionality is not currently supported.");
	fail(FZ_REPLY_CRITICALERROR);
}

void SshAuth::send_async_request(std::unique_ptr<CAsyncRequestNotification>&& notification)
{
	AsyncRequestHandle::Reply reply = [this](CAsyncRequestNotification* request) {
		pending_request_.reset();
		set_async_request_reply(request);
	};
	pending_request_ = controlSocket_.SendAsyncRequest(std::move(notification), async_request_type::waiting, std::move(reply));
}

void SshAuth::set_async_request_reply(CAsyncRequestNotification* notification)
{
	if (!notification) {
		return;
	}

	switch (notification->GetRequestID()) {
	case reqId_interactiveLogin:
		{
			auto& req = static_cast<CInteractiveLoginNotification&>(*notification);
			if (!req.responses_) {
				fail(FZ_REPLY_CANCELED | FZ_REPLY_DISCONNECTED);
				return;
			}
			set_interactive_responses(*req.responses_);
		}
		break;
	case reqId_password:
		{
			auto& req = static_cast<PasswordRequest&>(*notification);
			if (!req.password_) {
				fail(FZ_REPLY_CANCELED | FZ_REPLY_DISCONNECTED);
				return;
			}
			set_password(fz::to_utf8(*req.password_));
		}
		break;
	case reqId_otp:
		{
			auto& req = static_cast<OtpRequest&>(*notification);
			if (req.otp_.empty()) {
				fail(FZ_REPLY_CANCELED | FZ_REPLY_DISCONNECTED);
				return;
			}
			std::vector<std::string> responses{req.otp_};
			set_interactive_responses(responses);
		}
		break;
	case reqId_keyfile_password:
		{
			auto& req = static_cast<KeyfilePasswordRequest&>(*notification);
			if (!req.password_) {
				fail(FZ_REPLY_CANCELED | FZ_REPLY_DISCONNECTED);
				return;
			}
			set_keyfile_password(*req.password_);
		}
		break;
	default:
		log(logmsg::debug_warning, L"Unknown SSH authentication request reply id: %d", notification->GetRequestID());
		break;
	}
}
