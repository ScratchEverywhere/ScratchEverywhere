#include <net/websocket.hpp>

namespace net_detail {
struct WebSocketState {
    std::string error = "WebSockets are not available in the browser build";
};
} // namespace net_detail

WebSocket::WebSocket() : state(std::make_unique<net_detail::WebSocketState>()) {}
WebSocket::~WebSocket() = default;

void WebSocket::onMessage(MessageHandler) {}

bool WebSocket::connect(const std::string &, const std::vector<std::string> &, const std::vector<std::pair<std::string, std::string>> &, int) { return false; }

bool WebSocket::sendText(const std::string &) { return false; }
bool WebSocket::sendBinary(const std::string &) { return false; }
bool WebSocket::pump(int) { return false; }
void WebSocket::close(uint16_t) {}
bool WebSocket::isOpen() const { return false; }
bool WebSocket::receivedClose() const { return false; }
uint16_t WebSocket::closeCode() const { return 0; }
const std::string &WebSocket::closeReason() const {
    static const std::string empty;
    return empty;
}
const std::string &WebSocket::error() const { return state->error; }
