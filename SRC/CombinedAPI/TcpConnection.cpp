//----------------------------------------------------------------------------
//
//  Copyright (C) 2017, Northern Digital Inc. All rights reserved.
//
//  All Northern Digital Inc. ("NDI") Media and/or Sample Code and/or Sample Code
//  Documentation (collectively referred to as "Sample Code") is licensed and provided "as
//  is" without warranty of any kind. The licensee, by use of the Sample Code, warrants to
//  NDI that the Sample Code is fit for the use and purpose for which the licensee intends to
//  use the Sample Code. NDI makes no warranties, express or implied, that the functions
//  contained in the Sample Code will meet the licensee's requirements or that the operation
//  of the programs contained therein will be error free. This warranty as expressed herein is
//  exclusive and NDI expressly disclaims any and all express and/or implied, in fact or in
//  law, warranties, representations, and conditions of every kind pertaining in any way to
//  the Sample Code licensed and provided by NDI hereunder, including without limitation,
//  each warranty and/or condition of quality, merchantability, description, operation,
//  adequacy, suitability, fitness for particular purpose, title, interference with use or
//  enjoyment, and/or non infringement, whether express or implied by statute, common law,
//  usage of trade, course of dealing, custom, or otherwise. No NDI dealer, distributor, agent
//  or employee is authorized to make any modification or addition to this warranty.
//  In no event shall NDI nor any of its employees be liable for any direct, indirect,
//  incidental, special, exemplary, or consequential damages, sundry damages or any
//  damages whatsoever, including, but not limited to, procurement of substitute goods or
//  services, loss of use, data or profits, or business interruption, however caused. In no
//  event shall NDI's liability to the licensee exceed the amount paid by the licensee for the
//  Sample Code or any NDI products that accompany the Sample Code. The said limitations
//  and exclusions of liability shall apply whether or not any such damages are construed as
//  arising from a breach of a representation, warranty, guarantee, covenant, obligation,
//  condition or fundamental term or on any theory of liability, whether in contract, strict
//  liability, or tort (including negligence or otherwise) arising in any way out of the use of
//  the Sample Code even if advised of the possibility of such damage. In no event shall
//  NDI be liable for any claims, losses, damages, judgments, costs, awards, expenses or
//  liabilities of any kind whatsoever arising directly or indirectly from any injury to person
//  or property, arising from the Sample Code or any use thereof
//
//----------------------------------------------------------------------------

#include <iostream>
#include <string.h> // for memcpy

#include "TcpConnection.h"

#ifndef _WIN32
#include <fcntl.h>
#endif

namespace {
#ifdef _WIN32
constexpr auto kInvalidSocket = INVALID_SOCKET;
using Socket = SOCKET;
#else
constexpr int kInvalidSocket = -1;
using Socket = int;
#endif

bool connectWithTimeout(Socket socket, const addrinfo& address)
{
#ifdef _WIN32
	u_long nonBlocking = 1;
	if (ioctlsocket(socket, FIONBIO, &nonBlocking) != 0) return false;
#else
	if (socket >= FD_SETSIZE) return false;
	const int flags = fcntl(socket, F_GETFL, 0);
	if (flags < 0 || fcntl(socket, F_SETFL, flags | O_NONBLOCK) < 0) return false;
#endif

	bool connected = ::connect(socket, address.ai_addr, static_cast<int>(address.ai_addrlen)) == 0;
	if (!connected) {
		fd_set writable, failed;
		FD_ZERO(&writable);
		FD_ZERO(&failed);
		FD_SET(socket, &writable);
		FD_SET(socket, &failed);
		timeval wait = {2, 0};
#ifdef _WIN32
		const int nfds = 0;
		int errorSize = sizeof(int);
#else
		const int nfds = socket + 1;
		socklen_t errorSize = sizeof(int);
#endif
		int error = 0;
		connected = select(nfds, nullptr, &writable, &failed, &wait) > 0 &&
		            FD_ISSET(socket, &writable) &&
		            getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &errorSize) == 0 &&
		            error == 0;
	}

#ifdef _WIN32
	nonBlocking = 0;
	return connected && ioctlsocket(socket, FIONBIO, &nonBlocking) == 0;
#else
	return connected && fcntl(socket, F_SETFL, flags) == 0;
#endif
}
}

int TcpConnection::write(const char* buffer, int length) const
{
	if (!isConnected_) return -1;
#ifdef MSG_NOSIGNAL
	return send(ndiSocket_, buffer, length, MSG_NOSIGNAL);
#else
	return send(ndiSocket_, buffer, length, 0);
#endif
}

int TcpConnection::write(byte_t* buffer, int length) const
{
	return write((const char*)buffer, length);
}

int TcpConnection::read(char* buffer, int length) const
{
	return isConnected_ ? recv(ndiSocket_, buffer, length, 0) : -1;
}

int TcpConnection::read(byte_t* buffer, int length) const
{
	return read((char*)buffer, length);
}

bool TcpConnection::connect(const char* hostname)
{
	return connect(hostname, "8765");
}

bool TcpConnection::connect(const char* hostname, const char* port)
{
	disconnect();
#ifdef _WIN32
	if (!winsockReady_) return false;
#endif
	if (!hostname || !port) return false;
	addrinfo addressInfo{};
	addressInfo.ai_family = AF_INET;
	addressInfo.ai_socktype = SOCK_STREAM;
	addressInfo.ai_protocol = IPPROTO_TCP;

	addrinfo* addresses = nullptr;
	if (getaddrinfo(hostname, port, &addressInfo, &addresses) != 0) return false;
#ifdef _WIN32
	const DWORD timeout = 2000;
#else
	const timeval timeout = {2, 0};
#endif
	const auto* timeoutData = reinterpret_cast<const char*>(&timeout);
	for (auto* address = addresses; address; address = address->ai_next) {
		ndiSocket_ = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
		if (!socketIsValid()) continue;
		if (setsockopt(ndiSocket_, SOL_SOCKET, SO_RCVTIMEO, timeoutData, sizeof(timeout)) == 0 &&
		    setsockopt(ndiSocket_, SOL_SOCKET, SO_SNDTIMEO, timeoutData, sizeof(timeout)) == 0 &&
		    connectWithTimeout(ndiSocket_, *address)) {
			isConnected_ = true;
			break;
		}
		disconnect();
	}
	freeaddrinfo(addresses);
	return isConnected_;
}

bool TcpConnection::socketIsValid() const
{
	#ifdef _WIN32
	// On Windows, SOCKET type is unsigned, so a negative number cannot indicate invalid socket
	// so "all bits set" indicates invalid sockets:  #define INVALID_SOCKET (SOCKET)(~0)
	return ndiSocket_ != INVALID_SOCKET;
	#else
	// On Mac/Linux, sockets are simple. If the file descriptor is negative, the socket is invalid
	return ndiSocket_ >= 0;
	#endif
}

void TcpConnection::disconnect()
{
	if (socketIsValid()) {
	#ifdef _WIN32
	closesocket(ndiSocket_);
	#else
	close(ndiSocket_);
	#endif
	}
	ndiSocket_ = kInvalidSocket;
	isConnected_ = false;
}

void TcpConnection::init()
{
	#ifdef _WIN32
	// Initializes WinSock using the v2 implementation
	// See: https://msdn.microsoft.com/en-us/library/windows/desktop/ms738545%28v=vs.85%29.aspx
	winsockReady_ = WSAStartup(MAKEWORD(2,2), &wsaData_) == 0;
	#endif
	ndiSocket_ = kInvalidSocket;
	isConnected_ = false;
}

bool TcpConnection::isConnected() const
{
	return isConnected_;
}

TcpConnection::TcpConnection(const char* hostname, const char* port)
{
	init();
	connect(hostname, port);
}

TcpConnection::TcpConnection()
{
	init();
}

TcpConnection::~TcpConnection()
{
	disconnect();

	#ifdef _WIN32
	// An application must call the WSACleanup function for every successful time the WSAStartup function is called.
	if (winsockReady_) WSACleanup();
	#endif
}
