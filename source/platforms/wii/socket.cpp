#include <netinet/tcp.h>
#include <network.h>

#define SE_NET_USE_GETHOSTBYNAME
#define SE_NET_RANDOM(buf, len) false
#define SE_NET_SEND_FLAGS 0

#define SE_NET_SET_NONBLOCK(fd) fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | 0x04)

#define SE_NET_BLOCKING_CONNECT

#include <socket_bsd.hpp>
