// Real UDP multicast for the interactive simulator. Kept apart from the stack
// (and built without host_compat.h) so the socket headers stay out of its way.
#include "SimUdp.h"

#include <cstring>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET socket_t;
  #define closeSocket closesocket
#else
  #include <arpa/inet.h>
  #include <fcntl.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <unistd.h>
  typedef int socket_t;
  #define closeSocket close
#endif

long long simUdpJoin(uint32_t multicastAddress, uint16_t port) {
#ifdef _WIN32
  WSADATA wsa;
  if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
    return -1;
  }
#endif
  socket_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if ((long long)s < 0) {
    return -1;
  }
  int yes = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
  sockaddr_in local;
  memset(&local, 0, sizeof(local));
  local.sin_family = AF_INET;
  local.sin_addr.s_addr = htonl(INADDR_ANY);
  local.sin_port = htons(port);
  ip_mreq membership;
  membership.imr_multiaddr.s_addr = htonl(multicastAddress);
  membership.imr_interface.s_addr = htonl(INADDR_ANY);
  if (bind(s, (sockaddr *)&local, sizeof(local)) != 0
      || setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&membership, sizeof(membership)) != 0) {
    closeSocket(s);
    return -1;
  }
  char loop = 0; // do not hear our own telegrams
  setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));
#ifdef _WIN32
  u_long nonBlocking = 1;
  ioctlsocket(s, FIONBIO, &nonBlocking);
#else
  fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
  return (long long)s;
}

void simUdpClose(long long handle) {
  if (handle >= 0) {
    closeSocket((socket_t)handle);
  }
}

void simUdpSend(long long handle, uint32_t address, uint16_t port, const uint8_t *data, size_t length) {
  sockaddr_in to;
  memset(&to, 0, sizeof(to));
  to.sin_family = AF_INET;
  to.sin_addr.s_addr = htonl(address);
  to.sin_port = htons(port);
  sendto((socket_t)handle, (const char *)data, (int)length, 0, (sockaddr *)&to, sizeof(to));
}

int simUdpReceive(long long handle, uint8_t *data, size_t maxLength, uint32_t *address, uint16_t *port) {
  sockaddr_in from;
  socklen_t fromLength = sizeof(from);
  int length = (int)recvfrom((socket_t)handle, (char *)data, (int)maxLength, 0, (sockaddr *)&from, &fromLength);
  if (length > 0) {
    *address = ntohl(from.sin_addr.s_addr);
    *port = ntohs(from.sin_port);
  }
  return length;
}
