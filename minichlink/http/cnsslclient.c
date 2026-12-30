//Don't fortget to apt-get install libssl-dev
//#include <openssl/applink.c>

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/types.h>
#include <string.h>
#include "cnsslclient.h"

#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
#include "winsock2.h"
#define MSG_NOSIGNAL 0
#define NO_SSL 1
static uint8_t did_wsa_init;
#else
#define NO_SSL 1
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netdb.h>
#endif

#if !defined(NO_SSL) || !NO_SSL
#include <openssl/bio.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#endif

static uint8_t did_ssl_init;

struct cnsslinternal
{
#if !defined(NO_SSL) || !NO_SSL
	SSL_CTX * ctx;
	SSL     * c;
#else
	int ctx, c;
#endif
	int sock;
};

#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
int WinsockInit()
{
	if( !did_wsa_init )
	{
		WSADATA wsa;
		if( WSAStartup( MAKEWORD( 2, 2 ), &wsa ) != 0 )
		{
			fprintf( stderr, "WSAStartup failed.\n" );
			return -1;
		}
		did_wsa_init = 1;
	}
	return 0;
}
#endif

cnsslclient CNSSLMakeClient( const char * hostname, int portno, int encrypt )
{
	struct sockaddr_in serveraddr;
	struct hostent *server;

#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
	if( !did_wsa_init )
	{
		if( WinsockInit() ) return 0;
	}
	SOCKET sockfd = socket(AF_INET, SOCK_STREAM, 0);
	if( sockfd == INVALID_SOCKET )
	{
		fprintf( stderr, "Can't create socket. WSAGetLastError=%d\n", WSAGetLastError() );
#else
	int sockfd = socket(AF_INET, SOCK_STREAM, 0);
	if( sockfd < 0 )
	{
		fprintf( stderr, "Can't create socket.\n" );
#endif
		return 0;
	}

	server = gethostbyname(hostname);
	if (server == NULL) {
#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
		closesocket( sockfd );
#else
		close( sockfd );
#endif
		return 0;
	}

	memset((char *) &serveraddr, 0, sizeof(serveraddr));
	serveraddr.sin_family = AF_INET;
	memcpy((char *)&serveraddr.sin_addr.s_addr, (char *)server->h_addr, server->h_length);
	serveraddr.sin_port = htons(portno);

	if (connect(sockfd, (struct sockaddr*)&serveraddr, sizeof(serveraddr)) < 0) 
	{
		fprintf( stderr, "Connection failed.\n" );
#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
		closesocket( sockfd );
#else
		close( sockfd );
#endif
		return 0;
	}

	struct cnsslinternal * intl = malloc( sizeof( struct cnsslinternal ) );

#if defined(NO_SSL) && NO_SSL
	if( encrypt )
	{
#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
		fprintf( stderr, "ERROR: SSL Not currently supported in Win32\n" );
#else
		fprintf( stderr, "ERROR: compiled without SSL suport\n" );
#endif
		return 0;
	}
#else
	if( encrypt )
	{
		SSL_CTX *sslctx = 0;
		SSL *cSSL = 0;
		if( !did_ssl_init )
		{
			SSL_load_error_strings();
			SSL_library_init();
			SSL_load_error_strings();
			SSL_library_init();
			did_ssl_init = 1;
		}

		sslctx = SSL_CTX_new( SSLv23_client_method());
		SSL_CTX_set_options(sslctx, SSL_OP_SINGLE_DH_USE);

		cSSL = SSL_new(sslctx);
		SSL_set_fd( cSSL, sockfd );
		SSL_set_app_data( cSSL, encrypt );
		if( SSL_connect(cSSL) <= 0 )
		{
			fprintf( stderr, "SSL Attach failed.\n" );
			free( intl );
			return 0;
		}
		intl->c = cSSL;
		intl->ctx = sslctx;
	}
	else
#endif
	{
		intl->c = 0;
		intl->ctx = 0;
	}

	intl->sock = sockfd;
	return intl;
}

void CNSSLClose( cnsslclient c )
{
	struct cnsslinternal * intl = c;

#if defined(NO_SSL) && NO_SSL
#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
	closesocket( intl->sock );
#else
	close( intl->sock );
#endif
#else
	if( intl->c )   SSL_shutdown(intl->c);
	close( intl->sock );
	if( intl->c )   SSL_free(intl->c);
	if( intl->ctx ) SSL_CTX_free( intl->ctx );
#endif
	free( intl );
}

int CNSSLWrite( cnsslclient c, const void * data, int length )
{
	struct cnsslinternal * intl = c;
#if !defined(NO_SSL) || !NO_SSL
	if( intl->c )
	{
		return SSL_write(intl->c, data, length);
	}
	else
#endif
	{
		return send( intl->sock, data, length, MSG_NOSIGNAL );
	}
}

int CNSSLRead( cnsslclient c, void * data, int maxlen )
{
	struct cnsslinternal * intl = c;
#if !defined(NO_SSL) || !NO_SSL
	if( intl->c )
	{
		return SSL_read(intl->c, data, maxlen);
	}
	else
#endif
	{
		return recv( intl->sock, data, maxlen, 0 );
	}
}

void CNSSLShutdown()
{
#if !defined(NO_SSL) || !NO_SSL
	if( did_ssl_init )
	{
		ERR_free_strings();
		EVP_cleanup();
		CRYPTO_cleanup_all_ex_data();
#if OPENSSL_VERSION_NUMBER < 0x10100000L
		ERR_remove_thread_state(0);
#endif
	}
#endif
	did_ssl_init = 0;
#if defined(WINDOWS) || defined( WIN32 ) || defined( WIN64 )
	if( did_wsa_init )
	{
		WSACleanup();
		did_wsa_init = 0;
	}
#endif
}

int CNSSLGetSock( cnsslclient c )
{
	struct cnsslinternal * intl = c;
	return intl->sock;
}
