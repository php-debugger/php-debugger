/*
   +----------------------------------------------------------------------+
   | Xdebug                                                               |
   +----------------------------------------------------------------------+
   | Copyright (c) 2002-2026 Derick Rethans                               |
   +----------------------------------------------------------------------+
   | This source file is subject to version 1.01 of the Xdebug license,   |
   | that is bundled with this package in the file LICENSE, and is        |
   | available at through the world-wide-web at                           |
   | https://xdebug.org/license.php                                       |
   | If you did not receive a copy of the Xdebug license and are unable   |
   | to obtain it through the world-wide-web, please send a note to       |
   | derick@xdebug.org so we can mail you a copy immediately.             |
   +----------------------------------------------------------------------+
 */
#include "php_xdebug.h"
#include <string.h>
#include <sys/types.h>
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#ifndef PHP_WIN32
# if HAVE_POLL_H
#  include <poll.h>
# elif HAVE_SYS_POLL_H
#  include <sys/poll.h>
# endif
# include <unistd.h>
# include <sys/socket.h>
# include <sys/un.h>
# include <netinet/tcp.h>
# if HAVE_NETINET_IN_H
#  include <netinet/in.h>
# endif
# include <netdb.h>
# include <arpa/inet.h>
#else
# include <process.h>
# include <direct.h>
# include "win32/time.h"
# undef UNICODE
# include <winsock2.h>
# include <ws2tcpip.h>
# include <mstcpip.h>
# pragma comment (lib, "Ws2_32.lib")
# define PATH_MAX MAX_PATH
# define poll WSAPoll
#endif

#include "Zend/zend_extensions.h"

#include "com.h"

#include "base/base.h"
#include "debugger_private.h"
#include "handler_dbgp.h"
#include "ip_info.h"
#include "lib/arg.h"
#include "lib/crc32.h"
#include "lib/log.h"
#include "lib/trim.h"

ZEND_EXTERN_MODULE_GLOBALS(xdebug)

#if !WIN32 && !WINNT
static int xdebug_create_socket_unix(const char *path)
{
	struct sockaddr_un sa;
	int sockfd;

	if ((sockfd = socket(AF_UNIX, SOCK_STREAM, 0)) == SOCK_ERR) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "UNIX", "Creating socket for 'unix://%s', socket: %s.", path, strerror(errno));
		return SOCK_ERR;
	}

	sa.sun_family = AF_UNIX;
	strncpy(sa.sun_path, path, sizeof(sa.sun_path) - 1);
	if (connect(sockfd, (struct sockaddr*)&sa, sizeof(sa)) < 0) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "UNIX", "Creating socket for 'unix://%s', connect: %s.", path, strerror(errno));
		SCLOSE(sockfd);
		return (errno == EACCES) ? SOCK_ACCESS_ERR : SOCK_ERR;
	}

	/* Prevent the socket from being inherited by exec'd children */
	if (fcntl(sockfd, F_SETFD, FD_CLOEXEC) < 0) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "UNIX", "Creating socket for 'unix://%s', fcntl(FD_CLOEXEC): %s.", path, strerror(errno));
	}

	return sockfd;
}
#endif

#if !WIN32 && !WINNT

/* For OSX and FreeBSD */
# if !defined(SOL_TCP) && defined(IPPROTO_TCP)
#  define SOL_TCP IPPROTO_TCP
# endif
# if !defined(TCP_KEEPIDLE) && defined(TCP_KEEPALIVE)
#  define TCP_KEEPIDLE TCP_KEEPALIVE
# endif

void set_keepalive_options(int fd)
{
	int optval = 1;
	int optlen = sizeof(optval);
	int ret;

	ret = setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &optval, optlen);
	if (ret) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "KEEPALIVE", "Could not set SO_KEEPALIVE: %s.", strerror(errno));
		return;
	}

# if defined(TCP_KEEPIDLE)
	optval = 600;
	ret = setsockopt(fd, SOL_TCP, TCP_KEEPIDLE, &optval, optlen);
	if (ret) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "KEEPALIVE", "Could not set TCP_KEEPIDLE to %d: %s.", optval, strerror(errno));
		return;
	}
# endif

# if defined(TCP_KEEPCNT)
	optval = 20;
	ret = setsockopt(fd, SOL_TCP, TCP_KEEPCNT, &optval, optlen);
	if (ret) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "KEEPALIVE", "Could not set TCP_KEEPCNT to %d: %s.", optval, strerror(errno));
		return;
	}
# endif

# if defined(TCP_KEEPINTVL)
	optval = 60;
	ret = setsockopt(fd, SOL_TCP, TCP_KEEPINTVL, &optval, optlen);
	if (ret) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "KEEPALIVE", "Could not set TCP_KEEPINTVL to %d: %s.", optval, strerror(errno));
		return;
	}
# endif
}
#endif  // !WIN32 && !WINNT

bool socket_is_localhost(struct addrinfo *addr)
{
	switch (addr->ai_family) {
		char ip_name_buffer[256];

		case AF_INET: {
			struct sockaddr_in *addr_in = (struct sockaddr_in*) addr->ai_addr;
			inet_ntop(addr->ai_family, &addr_in->sin_addr, ip_name_buffer, sizeof(ip_name_buffer) - 1);

			return strcmp(ip_name_buffer, "127.0.0.1") == 0;
		}

		case AF_INET6: {
			struct sockaddr_in6 *addr_in6 = (struct sockaddr_in6*) addr->ai_addr;
			inet_ntop(addr->ai_family, &addr_in6->sin6_addr, ip_name_buffer, sizeof(ip_name_buffer) - 1);

			return strcmp(ip_name_buffer, "::1") == 0;
		}

		default:
			return false;
	}

	return false;
}

#if WIN32 || WINNT
# ifndef TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS
#  define TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS 0xFE /* -2 */
# endif
#endif  // WIN32 || WINNT

void disable_tcp_syn_transmissions_for_localhost(struct addrinfo *addr, int sockfd)
{
	bool is_localhost = socket_is_localhost(addr);

	xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_INFO, "LOCALHOST", "Connecting to localhost: %s", is_localhost ? "yes" : "no");
	if (!is_localhost) {
		return;
	}

#if WIN32 || WINNT
	{
		TCP_INITIAL_RTO_PARAMETERS rto;
		DWORD bytes = 0;
		memset(&rto, 0, sizeof(rto));
		rto.Rtt = TCP_INITIAL_RTO_DEFAULT_RTT;
		rto.MaxSynRetransmissions = TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS;
		(void)WSAIoctl(sockfd, SIO_TCP_INITIAL_RTO, &rto, sizeof(rto), NULL, 0, &bytes, NULL, NULL);
	}
#endif  // WIN32 || WINNT
}

static char* resolve_pseudo_hosts(const char *requested_hostname)
{
#if __linux__
	const char *pseudo_host;

	/* Does it start with 'xdebug://' or 'php_debugger://' ? */
	if (strncmp(requested_hostname, "xdebug://", strlen("xdebug://")) == 0) {
		pseudo_host = requested_hostname + strlen("xdebug://");
	} else if (strncmp(requested_hostname, "php_debugger://", strlen("php_debugger://")) == 0) {
		pseudo_host = requested_hostname + strlen("php_debugger://");
	} else {
		return NULL;
	}

	/* Check for 'gateway' pseudo host */
	if (strcmp(pseudo_host, "gateway") == 0) {
# if XDEBUG_GATEWAY_SUPPORT
		char *gateway = xdebug_get_gateway_ip();

		if (!gateway) {
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "GATEWAY", "Could not find network gateway to use for 'gateway' pseudo-host.");
			return NULL;
		}

		xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Found 'gateway' pseudo-host, with IP address '%s'.", gateway);
		return gateway;
# else
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "PSEUDO-GW-NO-SUPPORT", "Pseudo-host: '%s' is not supported on this host.", requested_hostname);
		return NULL;
# endif
	}

	/* Check for 'nameserver' pseudo host */
	if (strcmp(pseudo_host, "nameserver") == 0) {
# if XDEBUG_NAMESERVER_SUPPORT
		char *gateway = xdebug_get_private_nameserver();

		if (!gateway) {
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "NAMESERVER", "Could not find a private network nameserver for 'nameserver' pseudo-host.");
			return NULL;
		}

		xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Found 'nameserver' pseudo-host, with IP address '%s'.", gateway);
		return gateway;
# else
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "PSEUDO-NS-NO-SUPPORT", "Pseudo-host: '%s' is not supported on this host.", requested_hostname);
		return NULL;
# endif
	}

	xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "PSEUDO-UNKNOWN", "Unknown pseudo-host: '%s', only 'gateway' or 'nameserver' are supported.", requested_hostname);
#endif

	return NULL;
}

static int xdebug_create_socket(const char *hostname, int dport, int timeout)
{
	struct addrinfo            hints;
	struct addrinfo            *remote;
	struct addrinfo            *ptr;
	int                        status;
	int                        sockfd = 0;
	int                        sockerror;
	char                       sport[10];
	int                        actually_connected;
	struct sockaddr_in6        sa;
	socklen_t                  size = sizeof(sa);
#if WIN32|WINNT
	WSAPOLLFD                  ufds[1] = {0};
	WORD                       wVersionRequested;
	WSADATA                    wsaData;
	char                       optval = 1;
	u_long                     yes = 1;
	u_long                     no = 0;

	wVersionRequested = MAKEWORD(2, 2);
	WSAStartup(wVersionRequested, &wsaData);
#else
	struct pollfd              ufds[1];
	long                       optval = 1;
#endif

	if (!strncmp(hostname, "unix://", strlen("unix://"))) {
#if WIN32|WINNT
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "UNIX-WIN", "Creating Unix domain socket ('%s') on Windows is not supported.", hostname);
		return SOCK_ERR;
#else
		return xdebug_create_socket_unix(hostname + strlen("unix://"));
#endif
	}

	/* Make a string of the port number that can be used with getaddrinfo */
	snprintf(sport, sizeof(sport), "%d", dport);

	/* Create hints for getaddrinfo saying that we want IPv4 and IPv6 TCP stream sockets */
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;
	hints.ai_flags = AI_PASSIVE;

	/* Call getaddrinfo and return SOCK_ERR if the call fails for some reason */
	if ((status = getaddrinfo(hostname, sport, &hints, &remote)) != 0) {
#if WIN32|WINNT
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK1", "Creating socket for '%s:%d', getaddrinfo: %d.", hostname, dport, WSAGetLastError());
#else
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK1", "Creating socket for '%s:%d', getaddrinfo: %s.", hostname, dport, strerror(errno));
#endif
		return SOCK_ERR;
	}

	/* Go through every returned IP address */
	for (ptr = remote; ptr != NULL; ptr = ptr->ai_next) {
		/* Try to create the socket. If the creation fails continue on with the
		 * next IP address in the list */
		if ((sockfd = socket(ptr->ai_family, ptr->ai_socktype, ptr->ai_protocol)) == SOCK_ERR) {
#if WIN32|WINNT
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK2", "Creating socket for '%s:%d', socket: %d.", hostname, dport, WSAGetLastError());
#else
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK2", "Creating socket for '%s:%d', socket: %s.", hostname, dport, strerror(errno));
#endif
			continue;
		}

		/* Put socket in non-blocking mode so we can use poll for timeouts */
#ifdef WIN32
		status = ioctlsocket(sockfd, FIONBIO, &yes);
		if (SOCKET_ERROR == status) {
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK2", "Creating socket for '%s:%d', FIONBIO: %d.", hostname, dport, WSAGetLastError());
		}
#else
		fcntl(sockfd, F_SETFL, O_NONBLOCK);
#endif

#if !WIN32 && !WINNT
		/* Prevent the socket from being inherited by exec'd children on *nix (not necessary on Win) */
		if (fcntl(sockfd, F_SETFD, FD_CLOEXEC) < 0) {
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK2", "Creating socket for '%s:%d', fcntl(FD_CLOEXEC): %s.", hostname, dport, strerror(errno));
		}
#endif

		disable_tcp_syn_transmissions_for_localhost(ptr, sockfd);

		/* Try to connect to the newly created socket */
		/* Worth noting is that the port is set in the getaddrinfo call before */
		status = connect(sockfd, ptr->ai_addr, ptr->ai_addrlen);

		/* Determine if we got a connection. If no connection could be made
		 * we close the socket and continue with the next IP address in the list */
		if (status < 0) {
#ifdef WIN32
			errno = WSAGetLastError();
			if (errno != WSAEINPROGRESS && errno != WSAEWOULDBLOCK) {
				xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK3", "Creating socket for '%s:%d', connect: %d.", hostname, dport, errno);
#else
			if (errno == EACCES) {
				xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK3", "Creating socket for '%s:%d', connect: %s.", hostname, dport, strerror(errno));
				SCLOSE(sockfd);
				sockfd = SOCK_ACCESS_ERR;

				continue;
			}
			if (errno != EINPROGRESS) {
				xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK3", "Creating socket for '%s:%d', connect: %s.", hostname, dport, strerror(errno));
#endif
				SCLOSE(sockfd);
				sockfd = SOCK_ERR;

				continue;
			}

			ufds[0].fd = sockfd;
#if WIN32|WINNT
			ufds[0].events = POLLIN | POLLOUT;
#else
			ufds[0].events = POLLIN | POLLOUT | POLLPRI;
#endif
			while (1) {
				sockerror = poll(ufds, 1, timeout);

#if WIN32|WINNT
				errno = WSAGetLastError();
				if (errno == WSAEINPROGRESS || errno == WSAEWOULDBLOCK) {
					/* XXX introduce retry count? */
					continue;
				}
#endif
				/* If an error occured when doing the poll */
				if (sockerror == SOCK_ERR) {
#if WIN32|WINNT
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK4", "Creating socket for '%s:%d', WSAPoll error: %d (%d, %d).", hostname, dport, WSAGetLastError(), sockerror, errno);
#else
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK4", "Creating socket for '%s:%d', poll error: %s (%d).", hostname, dport, strerror(errno), sockerror);
#endif
					sockerror = SOCK_ERR;
					break;
				}

				/* A timeout occured when polling the socket */
				if (sockerror == 0) {
					sockerror = SOCK_TIMEOUT_ERR;
					break;
				}

				/* If the poll was successful but an error occured */
				if (ufds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
#if WIN32|WINNT
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK4", "Creating socket for '%s:%d', WSAPoll success, but error: %d (%d).", hostname, dport, WSAGetLastError(), ufds[0].revents);
#else
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK4", "Creating socket for '%s:%d', poll success, but error: %s (%d).", hostname, dport, strerror(errno), ufds[0].revents);
#endif
					sockerror = SOCK_ERR;
					break;
				}

				/* If the poll was successful break out */
				if (ufds[0].revents & (POLLIN | POLLOUT)) {
					sockerror = sockfd;
					break;
				} else {
					/* We should never get here, but added as a failsafe to break out from any loops */
#if WIN32|WINNT
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK4", "Creating socket for '%s:%d', WSAPoll: %d.", hostname, dport, WSAGetLastError());
#else
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK4", "Creating socket for '%s:%d', poll: %s.", hostname, dport, strerror(errno));
#endif
					sockerror = SOCK_ERR;
					break;
				}
			}

			if (sockerror > 0) {
				actually_connected = getpeername(sockfd, (struct sockaddr *)&sa, &size);
				if (actually_connected == -1) {
#if WIN32|WINNT
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK5", "Creating socket for '%s:%d', getpeername: %d.", hostname, dport, WSAGetLastError());
#else
					xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK5", "Creating socket for '%s:%d', getpeername: %s.", hostname, dport, strerror(errno));
#endif
					sockerror = SOCK_ERR;
				}
			}

			/* If there where some errors close the socket and continue with the next IP address */
			if (sockerror < 0) {
				SCLOSE(sockfd);
				sockfd = sockerror;

				continue;
			}
		}

		break;
	}

	/* Free the result returned by getaddrinfo, as well as the duplicated hostname */
	freeaddrinfo(remote);

	/* If we got a socket, set the option "No delay" to true (1) */
	if (sockfd > 0) {
#ifdef WIN32
		status = ioctlsocket(sockfd, FIONBIO, &no);
		if (SOCKET_ERROR == status) {
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "SOCK6", "Creating socket for '%s:%d', FIONBIO: %d.", hostname, dport, WSAGetLastError());
		}
#else
		fcntl(sockfd, F_SETFL, 0);
#endif

		setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &optval, sizeof(optval));
#if !WIN32 && !WINNT
		set_keepalive_options(sockfd);
#endif

		/* Now we have a socket, update the last seen hostname and port */
		if (XG_DBG(context).connected_hostname) {
			xdfree(XG_DBG(context).connected_hostname);
		}
		XG_DBG(context).connected_hostname = xdstrdup(hostname);
		XG_DBG(context).connected_port = dport;
	}

	return sockfd;
}

void xdebug_close_socket(int socketfd)
{
	SCLOSE(socketfd);
}

static zval *get_client_discovery_address(char **header)
{
	xdebug_arg *headers;
	int         i;
	zval       *remote_addr = NULL;

	xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Checking for client discovery headers: '%s'.", XINI_DBG(client_discovery_header));

	headers = xdebug_arg_ctor();
	xdebug_explode(",", XINI_DBG(client_discovery_header), headers, -1);

	for (i = 0; i < headers->c; ++i) {
		char *header_name = xdebug_trim(headers->args[i]);

		xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Checking header '%s'.", header_name);
		remote_addr = xdebug_lib_find_in_track_vars(TRACK_VARS_SERVER, header_name, HASH_KEY_STRLEN(header_name));

		if (remote_addr) {
			*header = header_name;
			xdebug_arg_dtor(headers);
			return remote_addr;
		}

		xdfree(header_name);
	}

	xdebug_arg_dtor(headers);
	return NULL;
}

/* Starting the debugger */
static void xdebug_init_normal_debugger(xdebug_str *connection_attempts)
{
	zval *remote_addr = NULL;
	char *cp = NULL;
	int   cp_found = 0;
	char *header = NULL;

	if (!XINI_DBG(discover_client_host)) {
		char *pseudo_hostname = resolve_pseudo_hosts(XINI_DBG(client_host));

		if (pseudo_hostname) {
			xdebug_str_add_fmt(connection_attempts, "%s:%ld (through xdebug.client_host/xdebug.client_port, from %s)", pseudo_hostname, XINI_DBG(client_port), XINI_DBG(client_host));
			xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Connecting to resolved address/port: %s:%ld.", pseudo_hostname, (long int) XINI_DBG(client_port));

			XG_DBG(context).socket = xdebug_create_socket(pseudo_hostname, XINI_DBG(client_port), XINI_DBG(connect_timeout_ms));
			xdfree(pseudo_hostname);
			return;
		}

		xdebug_str_add_fmt(connection_attempts, "%s:%ld (through xdebug.client_host/xdebug.client_port)", XINI_DBG(client_host), XINI_DBG(client_port));
		xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Connecting to configured address/port: %s:%ld.", XINI_DBG(client_host), (long int) XINI_DBG(client_port));

		XG_DBG(context).socket = xdebug_create_socket(XINI_DBG(client_host), XINI_DBG(client_port), XINI_DBG(connect_timeout_ms));
		return;
	}

	/* Discover client host section */
	remote_addr = get_client_discovery_address(&header);

	if (remote_addr && strstr(Z_STRVAL_P(remote_addr), "://")) {
		if (header) {
			xdfree(header);
			header = NULL;
		}
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "INVADDR", "Invalid remote address provided containing URI spec '%s'.", Z_STRVAL_P(remote_addr));

		remote_addr = NULL;
	}

	if (!remote_addr) {
		if (header) {
			xdfree(header);
		}
		xdebug_str_add_fmt(connection_attempts, "%s:%ld (fallback through xdebug.client_host/xdebug.client_port)", XINI_DBG(client_host), XINI_DBG(client_port));
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "HDR", "Could not discover client host through HTTP headers, connecting to configured address/port: %s:%ld.", XINI_DBG(client_host), (long int) XINI_DBG(client_port));

		XG_DBG(context).socket = xdebug_create_socket(XINI_DBG(client_host), XINI_DBG(client_port), XINI_DBG(connect_timeout_ms));
		return;
	}

	/* Use first IP according to RFC 7239 */
	cp = strchr(Z_STRVAL_P(remote_addr), ',');
	if (cp) {
		*cp = '\0';
		cp_found = 1;
	}

	xdebug_str_add_fmt(connection_attempts, "%s:%ld (from %s HTTP header)", Z_STRVAL_P(remote_addr), XINI_DBG(client_port), header);
	xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Client host discovered through HTTP header, connecting to %s:%ld.", Z_STRVAL_P(remote_addr), (long int) XINI_DBG(client_port));
	xdfree(header);

	XG_DBG(context).socket = xdebug_create_socket(Z_STRVAL_P(remote_addr), XINI_DBG(client_port), XINI_DBG(connect_timeout_ms));

	if (XG_DBG(context).socket < 0) {
		xdebug_str_add_fmt(connection_attempts, ", %s:%ld (fallback through xdebug.client_host/xdebug.client_port)", XINI_DBG(client_host), XINI_DBG(client_port));
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "CON", "Could not connect to client host discovered through HTTP headers, connecting to configured address/port: %s:%ld.", XINI_DBG(client_host), (long int) XINI_DBG(client_port));

		XG_DBG(context).socket = xdebug_create_socket(XINI_DBG(client_host), XINI_DBG(client_port), XINI_DBG(connect_timeout_ms));
	}

	/* Replace the ',', in case we had changed the original header due
	 * to multiple values */
	if (cp_found) {
		*cp = ',';
	}
}

static void xdebug_init_cloud_debugger(const char *cloud_id)
{
	unsigned long  crc = xdebug_crc32(cloud_id, strlen(cloud_id));
	char          *host;

	host = xdebug_sprintf("%c.cloud.xdebug.com", (crc & 0x0f) + 'a');

	xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Connecting to configured address/port: %s:%ld.", host, XDEBUG_CLOUD_PORT);
	XG_DBG(context).socket = xdebug_create_socket(host, XDEBUG_CLOUD_PORT, XINI_DBG(connect_timeout_ms));

	xdfree(host);
}

/**
 * dXXXXXXa-cXXa-4XX7-9XX3-fXXXXXXXXXX0
 */
static int ide_key_is_cloud_id(void)
{
	const char *k = XG_DBG(ide_key);

	if (strlen(k) != 36) {
		return 0;
	}

	if (k[8] != '-' || k[13] != '-' || k[18] != '-' || k[23] != '-') {
		return 0;
	}

	return 1;
}

/* Reports a failed connection attempt the same way wherever it was made: at
 * request start, from xdebug_connect_to_client() or xdebug_break(), or when a
 * forked child opens its own session.
 *
 * These are logged at XLOG_WARN, so they go to xdebug.log and to the
 * diagnostics xdebug_info() shows, but never to PHP's error log. Xdebug logs
 * them at XLOG_ERR, which reaches PHP's error log (stderr, for the CLI) when
 * xdebug.log is not set. Here xdebug.start_with_request defaults to 'yes', so
 * that would print a line for every request and every CLI command made while
 * no IDE is listening. */
static void xdebug_log_connection_failure(xdebug_str *connection_attempts)
{
	if (XG_DBG(context).socket == -1) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "NOCON", "Could not connect to debugging client. Tried: %s.", connection_attempts->d);
	} else if (XG_DBG(context).socket == -2) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "TIMEOUT", "Time-out connecting to debugging client, waited: " ZEND_LONG_FMT " ms. Tried: %s.", XINI_DBG(connect_timeout_ms), connection_attempts->d);
	} else if (XG_DBG(context).socket == -3) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_WARN, "NOPERM", "No permission connecting to debugging client (%s). This could be SELinux related.", connection_attempts->d);
	}
}

/* With 'rebuild_stack', the stack is rebuilt from the running calls once there is
 * a connection, and before the IDE can ask for it. Without it, the stack is
 * still compared with the running calls if it might be out of step with them. */
static void xdebug_init_debugger(bool rebuild_stack)
{
	xdebug_str *connection_attempts = xdebug_str_new();
	bool        used_early_attempt = false;

	/* Get handler from mode */
	XG_DBG(context).handler = &xdebug_handler_dbgp;

	/* If a connection was already attempted by early connect at RINIT, use
	 * its result and skip straight to protocol initialization.
	 *
	 * That result only stands for the first initialisation of the request,
	 * so the flag is cleared here. Any later initialisation must make its
	 * own attempt: a forked child restarting the debugger (the socket it
	 * inherited is the parent's, and has just been closed), or a mid-request
	 * xdebug_connect_to_client() / xdebug_break() after an earlier session
	 * ended or the early attempt failed. Otherwise such a call would report
	 * "Could not connect" without having tried.
	 *
	 * A failed early attempt has already been reported, with the addresses
	 * it really tried, so it is not reported a second time here. */
	if (XG_BASE(early_connection)) {
		XG_BASE(early_connection) = 0;
		used_early_attempt = true;
		xdebug_str_add_fmt(connection_attempts, "%s:%ld (through xdebug.client_host/xdebug.client_port)", XINI_DBG(client_host), XINI_DBG(client_port));
	} else {
		if (strcmp(XINI_DBG(cloud_id), "") != 0) {
			xdebug_init_cloud_debugger(XINI_DBG(cloud_id));
			XG_DBG(context).host_type = XDEBUG_CLOUD;
		} else if (XG_DBG(ide_key) && ide_key_is_cloud_id()) {
			xdebug_init_cloud_debugger(XG_DBG(ide_key));
			XG_DBG(context).host_type = XDEBUG_CLOUD_FROM_TRIGGER_VALUE;
		} else {
			xdebug_init_normal_debugger(connection_attempts);
			XG_DBG(context).host_type = XDEBUG_NORMAL;
		}
	}

	/* Check whether we're connected, or why not */
	if (XG_DBG(context).socket >= 0) {
		xdebug_log(XLOG_CHAN_DEBUG, XLOG_INFO, "Connected to debugging client: %s.", connection_attempts->d);
		xdebug_mark_debug_connection_pending();
		xdebug_debugger_detect_program_name();

		if (rebuild_stack) {
			xdebug_rebuild_stack();
		} else if (XG_BASE(stack_needs_sync) && EG(current_execute_data)) {
			/* An earlier session in this request left the observer on, but
			 * the engine does not report every call to it */
			xdebug_sync_stack(EG(current_execute_data));
		}

		if (!XG_DBG(context).handler->remote_init(&(XG_DBG(context)), XDEBUG_REQ)) {
			/* The request could not be started, close the socket to prevent fd leak */
			xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_ERR, "SES-INIT", "The debug session could not be started. Tried: %s.", connection_attempts->d);
			xdebug_close_socket(XG_DBG(context).socket);
			XG_DBG(context).socket = -1;
		} else {
			/* All is well, turn off script time outs */
			zend_unset_timeout();
			EG(timeout_seconds) = 0;
			zend_set_timeout(EG(timeout_seconds), 0);
		}
	} else if (!used_early_attempt) {
		xdebug_log_connection_failure(connection_attempts);
	}

	if (XINI_DBG(on_demand_debugging_enabled)) {
		XG_BASE(statement_handler_enabled) = XG_DBG(remote_connection_enabled);
	}

	xdebug_str_free(connection_attempts);
}

/* Early TCP connect at RINIT — establishes socket before EXT_STMT decision.
 * Does NOT do DBGp protocol handshake (needs program_name from first op_array).
 * The handshake happens later in xdebug_debug_init_if_requested_at_startup()
 * which will see the open socket and skip the connect step.
 *
 * A failed attempt is reported here. Without on-demand debugging (or the
 * control socket), RINIT turns the observer off when this fails, so
 * xdebug_init_debugger() never runs for the request, and this is the only
 * place that can say the IDE was not reached.
 *
 * XG_BASE(early_connection) is set only once an attempt has really been made:
 * cloud connections are not probed here, and xdebug_init_debugger() must
 * still make their attempt itself. */
int xdebug_early_connect_to_client(void)
{
	xdebug_str *connection_attempts = xdebug_str_new();

	XG_DBG(context).handler = &xdebug_handler_dbgp;

	/* Cloud connections can't be probed early */
	if (strcmp(XINI_DBG(cloud_id), "") != 0) {
		xdebug_str_free(connection_attempts);
		return 1; /* Assume available */
	}
	if (XG_DBG(ide_key) && ide_key_is_cloud_id()) {
		xdebug_str_free(connection_attempts);
		return 1; /* Assume available */
	}

	xdebug_init_normal_debugger(connection_attempts);
	XG_DBG(context).host_type = XDEBUG_NORMAL;
	XG_BASE(early_connection) = 1;

	if (XG_DBG(context).socket < 0) {
		xdebug_log_connection_failure(connection_attempts);
	}

	xdebug_str_free(connection_attempts);

	/* Return whether connection succeeded */
	return (XG_DBG(context).socket >= 0) ? 1 : 0;
}

void xdebug_abort_debugger(void)
{
	if (XG_DBG(remote_connection_enabled)) {
		xdebug_mark_debug_connection_not_active();
	}
}

void xdebug_restart_debugger(void)
{
	xdebug_abort_debugger();
	xdebug_init_debugger(false);
}

void xdebug_mark_debug_connection_active(void)
{
	XG_DBG(remote_connection_enabled) = 1;
	XG_DBG(remote_connection_pid) = xdebug_get_pid();
	/* Activate observer when debugger connects (including mid-request via xdebug_connect_to_client) */
	XG_BASE(observer_active) = 1;
	/* A new session must be able to break on the next statement. The flag
	 * may have been cleared by an earlier session in this process: a forked
	 * child inherits it from the parent, which turns it off after a 'run'
	 * with no breakpoints set. The command loop turns it off again if the
	 * IDE asks for nothing that needs it. */
	XG_BASE(statement_handler_enabled) = true;
	/* A session is now active: let the engine call the statement handler.
	 * PHP resets EG(no_extensions) at the start of each ordinary request, so
	 * this reset matters in long-lived workers such as FrankenPHP worker
	 * mode, where setup runs once per worker. Without it, the flag would
	 * stay set for later requests handled by that worker. */
	EG(no_extensions) = 0;
}

void xdebug_mark_debug_connection_pending(void)
{
	XG_DBG(remote_connection_enabled) = 0;
	XG_DBG(remote_connection_pid) = 0;
}

void xdebug_mark_debug_connection_not_active(void)
{
	if (XG_DBG(remote_connection_enabled)) {
		xdebug_close_socket(XG_DBG(context).socket);
		XG_DBG(context).socket = -1;
	}

	XG_DBG(remote_connection_enabled) = 0;
	XG_DBG(remote_connection_pid) = 0;
}

bool xdebug_should_ignore(void)
{
	const char *ignore_value;
	const char *found_in_global;

	ignore_value = xdebug_lib_find_in_globals("XDEBUG_IGNORE", &found_in_global);
	if (!ignore_value) {
		ignore_value = xdebug_lib_find_in_globals("PHP_DEBUGGER_IGNORE", &found_in_global);
	}

	if (!ignore_value) {
		return false;
	}

	if ((strcmp(ignore_value, "no") == 0) || (strcmp(ignore_value, "0") == 0)) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_INFO, "IGN", "Not ignoring present 'XDEBUG_IGNORE' %s variable, because the value is '%s'.", found_in_global, ignore_value);
		return false;
	}

	xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_DEBUG, "IGN", "Not activating because an 'XDEBUG_IGNORE' %s variable is present, with value '%s'.", found_in_global, ignore_value);
	return true;
}


void xdebug_debug_init_if_requested_on_connect_to_client(void)
{
	if (xdebug_should_ignore()) {
		return;
	}

	if (!xdebug_is_debug_connection_active()) {
		xdebug_init_debugger(false);
	}
}

void xdebug_debug_init_if_requested_on_error(void)
{
	if (!xdebug_lib_start_upon_error()) {
		return;
	}

	/* There is no stack outside of a request, for example while the SAPI is
	 * still reading it. RINIT would close a session that started there. */
	if (!XG_BASE(stack)) {
		return;
	}

	if (!xdebug_is_debug_connection_active()) {
		/* Calls are not recorded while the observer is off, which it is for
		 * code that a FrankenPHP worker runs between two requests */
		xdebug_init_debugger(!XG_BASE(observer_active));
	}
}

void xdebug_debug_init_if_requested_on_xdebug_break(void)
{
	if (xdebug_is_debug_connection_active()) {
		return;
	}

	if (xdebug_lib_start_if_mode_is_trigger()) {
		xdebug_init_debugger(false);
	}
}

void xdebug_update_ide_key(char *new_key)
{
	if (XG_DBG(ide_key)) {
		xdfree(XG_DBG(ide_key));
	}
	XG_DBG(ide_key) = xdstrdup(new_key);
}

/* Values that are not strings, such as the array from '?XDEBUG_SESSION_START[]=',
 * are ignored. Converting one raises a warning, and in a FrankenPHP worker that
 * calls the application's error handler from within the activation checks. */
static zval *find_session_start_variable(const char *name)
{
	zval *value;

	if ((value = xdebug_lib_find_in_track_vars(TRACK_VARS_ENV, name, strlen(name))) != NULL && Z_TYPE_P(value) == IS_STRING) {
		return value;
	}
	if ((value = xdebug_lib_find_in_track_vars(TRACK_VARS_GET, name, strlen(name))) != NULL && Z_TYPE_P(value) == IS_STRING) {
		return value;
	}
	if ((value = xdebug_lib_find_in_track_vars(TRACK_VARS_POST, name, strlen(name))) != NULL && Z_TYPE_P(value) == IS_STRING) {
		return value;
	}

	return NULL;
}

/* Looks up the 'XDEBUG_' spelling of an environment variable first, then the
 * 'PHP_DEBUGGER_' one, and reports back which of the two won. '*found_name' is
 * only written when one of them is set, so a caller that seeds it with a
 * default keeps that default when this returns NULL. */
static char *find_session_start_env(const char *xdebug_name, const char *php_debugger_name, const char **found_name)
{
	char *value;

	if ((value = getenv(xdebug_name)) != NULL) {
		*found_name = xdebug_name;
		return value;
	}

	if ((value = getenv(php_debugger_name)) != NULL) {
		*found_name = php_debugger_name;
		return value;
	}

	return NULL;
}

/* The session cookie is named after the spelling the trigger used, so that a
 * 'PHP_DEBUGGER_*' request gets a 'PHP_DEBUGGER_SESSION' cookie. Both cookie
 * names are accepted on the way back in, see trigger_enabled() in
 * src/lib/lib.c.
 *
 * This matches on the namespace prefix rather than on the individual trigger
 * names, so it maps the whole 'PHP_DEBUGGER_*' family and not just the
 * SESSION_START / CONFIG names the callers below happen to pass. Anything
 * without that prefix gets the 'xdebug' cookie. */
static const char *session_cookie_name_for(const char *trigger_name)
{
	if (strncmp(trigger_name, "PHP_DEBUGGER_", strlen("PHP_DEBUGGER_")) == 0) {
		return "PHP_DEBUGGER_SESSION";
	}

	return "XDEBUG_SESSION";
}

int xdebug_handle_start_session(void)
{
	int         activate_session = 0;
	int         session_start_found = 0;
	zval       *dummy = NULL;
	char       *dummy_env = NULL;
	const char *trigger_name = "XDEBUG_SESSION_START";

	/* Return cached result if already checked this request to avoid duplicate side effects */
	if (XG_DBG(start_session_result) != -1) {
		return XG_DBG(start_session_result);
	}

	/* Check if session start trigger is present */
	if ((dummy = find_session_start_variable("XDEBUG_SESSION_START")) == NULL) {
		if ((dummy = find_session_start_variable("PHP_DEBUGGER_SESSION_START")) != NULL) {
			trigger_name = "PHP_DEBUGGER_SESSION_START";
		}
	}

	if (dummy != NULL && !SG(headers_sent)) {
		const char *cookie_name = session_cookie_name_for(trigger_name);

		session_start_found = 1;

		if (!xdebug_lib_has_shared_secret()) {
			xdebug_log(XLOG_CHAN_DEBUG, XLOG_DEBUG, "Found '%s' HTTP variable, with value '%s'", trigger_name, Z_STRVAL_P(dummy));

			convert_to_string_ex(dummy);
			xdebug_update_ide_key(Z_STRVAL_P(dummy));

			xdebug_setcookie(cookie_name, strlen(cookie_name), Z_STRVAL_P(dummy), Z_STRLEN_P(dummy), 0, "/", 1, NULL, 0, 0, 1, 0);
			activate_session = 1;
		}
	} else if (
		(dummy_env = find_session_start_env("XDEBUG_SESSION_START", "PHP_DEBUGGER_SESSION_START", &trigger_name)) != NULL
	) {
		const char *cookie_name = session_cookie_name_for(trigger_name);

		session_start_found = 1;

		if (!xdebug_lib_has_shared_secret()) {
			xdebug_log(XLOG_CHAN_DEBUG, XLOG_DEBUG, "Found '%s' ENV variable, with value '%s'", trigger_name, dummy_env);

			xdebug_update_ide_key(dummy_env);

			if (!SG(headers_sent)) {
				xdebug_setcookie(cookie_name, strlen(cookie_name), XG_DBG(ide_key), strlen(XG_DBG(ide_key)), 0, "/", 1, NULL, 0, 0, 1, 0);
			}

			activate_session = 1;
		}
	} else if (
		find_session_start_env("XDEBUG_CONFIG", "PHP_DEBUGGER_CONFIG", &trigger_name) != NULL
	) {
		const char *cookie_name = session_cookie_name_for(trigger_name);

		session_start_found = 1;

		if (!xdebug_lib_has_shared_secret()) {
			xdebug_log(XLOG_CHAN_DEBUG, XLOG_DEBUG, "Found '%s' ENV variable", trigger_name);

			if (XG_DBG(ide_key) && *XG_DBG(ide_key) && !SG(headers_sent)) {
				xdebug_setcookie(cookie_name, strlen(cookie_name), XG_DBG(ide_key), strlen(XG_DBG(ide_key)), 0, "/", 1, NULL, 0, 0, 1, 0);
				activate_session = 1;
			}
		}
	}

	/* Log warning if session start was found but shared secret is configured */
	if (session_start_found && xdebug_lib_has_shared_secret()) {
		xdebug_log_ex(XLOG_CHAN_DEBUG, XLOG_INFO, "TRGSEC-LEGACY", "Not activating through legacy method because xdebug.trigger_value is set");
	}

	/* Cache result to make this function idempotent */
	XG_DBG(start_session_result) = activate_session;

	return activate_session;
}

static void xdebug_handle_stop_session(void)
{
	/* Remove session cookie if requested */
	if (
		((
			xdebug_lib_find_in_track_vars(TRACK_VARS_GET, "XDEBUG_SESSION_STOP", sizeof("XDEBUG_SESSION_STOP") - 1) != NULL
		) || (
			xdebug_lib_find_in_track_vars(TRACK_VARS_POST, "XDEBUG_SESSION_STOP", sizeof("XDEBUG_SESSION_STOP") - 1) != NULL
		) || (
			xdebug_lib_find_in_track_vars(TRACK_VARS_GET, "PHP_DEBUGGER_SESSION_STOP", sizeof("PHP_DEBUGGER_SESSION_STOP") - 1) != NULL
		) || (
			xdebug_lib_find_in_track_vars(TRACK_VARS_POST, "PHP_DEBUGGER_SESSION_STOP", sizeof("PHP_DEBUGGER_SESSION_STOP") - 1) != NULL
		))
		&& !SG(headers_sent)
	) {
		/* We don't know which of the two spellings the session cookie was set
		 * under, and both are honoured on the way in, so clear both. */
		xdebug_setcookie("XDEBUG_SESSION", sizeof("XDEBUG_SESSION") - 1, (char*) "", 0, 0, "/", 1, NULL, 0, 0, 1, 0);
		xdebug_setcookie("PHP_DEBUGGER_SESSION", sizeof("PHP_DEBUGGER_SESSION") - 1, (char*) "", 0, 0, "/", 1, NULL, 0, 0, 1, 0);
	}
}

void xdebug_debug_init_if_requested_at_startup(void)
{
	char *found_trigger_value = NULL;

	if (XG_DBG(detached)) {
		return;
	}

	if (xdebug_is_debug_connection_active()) {
		return;
	}

	if (xdebug_should_ignore()) {
		return;
	}

	if (EXPECTED(XG_BASE(observer_active))) {
		if (
			/* First, as RINIT does: it also sets the cookie and IDE key when
			 * start_with_request=yes starts the session anyway */
			(!xdebug_lib_never_start_with_request() && xdebug_handle_start_session()) ||
			xdebug_lib_start_with_request() ||
			xdebug_lib_start_with_trigger(&found_trigger_value)
		) {
			if (found_trigger_value) {
				xdebug_update_ide_key(found_trigger_value);
			}
			xdebug_init_debugger(false);
		}

		if (found_trigger_value) {
			xdfree(found_trigger_value);
		}
	}

	xdebug_handle_stop_session();
}
