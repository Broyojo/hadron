/* getaddrinfo on the computer's own name and on localhost, against what Windows answers.
 *
 * macOS names the computer "name.local", and resolving that name with the host's getaddrinfo
 * sends multicast DNS queries, which macOS holds until the user allows the program local network
 * access: each lookup waited 35 s and then failed. Windows answers its own name from its
 * interfaces at once (findings: "Every launch waited 35 s for the Mac's own name"), and so must
 * Wine. Checked, for each name and for AF_UNSPEC, AF_INET and AF_INET6:
 *
 * - the computer's own name (gethostname), its first label, and "" answer within a second, with
 *   addresses of the requested family only, IPv6 listed before IPv4 for AF_UNSPEC, as the win11
 *   VM's hostprobe answered;
 * - localhost answers ::1 and 127.0.0.1 for AF_UNSPEC, in that order, 127.0.0.1 for AF_INET and
 *   ::1 for AF_INET6, as Windows does;
 * - with AI_NUMERICHOST every name fails with WSAHOST_NOT_FOUND (EAI_NONAME), as Microsoft's
 *   documentation of the flag says, and a numeric address still resolves;
 * - with AI_CANONNAME the own name's first result carries a canonical name;
 * - DnsQuery_A of the own name, type A and AAAA, answers within a second.
 *
 * Exit 0 when all hold, 1 otherwise. Every result is printed, so a run on Windows can be compared
 * line by line.
 * Build: x86_64-w64-mingw32-clang -O1 own-host-name.c -o own-host-name.exe -lws2_32 -ldnsapi
 * Usage: own-host-name.exe [report file]      (the report goes to stdout without one) */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windns.h>
#include <stdio.h>
#include <string.h>

static FILE *out;
static int failures;

static void check( int ok, const char *what )
{
    fprintf( out, "%s %s\n", ok ? "ok  " : "FAIL", what );
    if (!ok) failures++;
}

static const char *family_name( int family )
{
    return family == AF_INET ? "AF_INET" : family == AF_INET6 ? "AF_INET6" : "AF_UNSPEC";
}

struct result
{
    int ret;
    DWORD ms;
    int count, v4, v6, v4_after_v6, v6_after_v4, has_canon;
    int first_loop6, first_loop4; /* index of ::1 and 127.0.0.1, or -1 */
};

static void lookup( const char *node, int family, int flags, struct result *r )
{
    ADDRINFOA hints = {0}, *info = NULL, *ai;
    char addr[INET6_ADDRSTRLEN + 16];
    DWORD start;
    int i;

    memset( r, 0, sizeof(*r) );
    r->first_loop6 = r->first_loop4 = -1;
    hints.ai_family = family;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = flags;
    start = GetTickCount();
    r->ret = getaddrinfo( node, "80", &hints, &info );
    r->ms = GetTickCount() - start;
    fprintf( out, "     getaddrinfo(\"%s\", %s, flags %#x): %d in %lu ms\n", node, family_name( family ),
             flags, r->ret, r->ms );
    if (r->ret) return;
    r->has_canon = info->ai_canonname && info->ai_canonname[0];
    if (r->has_canon) fprintf( out, "       canonname %s\n", info->ai_canonname );
    for (ai = info, i = 0; ai; ai = ai->ai_next, i++)
    {
        DWORD len = sizeof(addr);

        r->count++;
        if (WSAAddressToStringA( ai->ai_addr, ai->ai_addrlen, NULL, addr, &len )) strcpy( addr, "?" );
        fprintf( out, "       %s\n", addr );
        if (ai->ai_family == AF_INET)
        {
            const struct sockaddr_in *sin = (const struct sockaddr_in *)ai->ai_addr;
            r->v4++;
            if (r->v6) r->v4_after_v6 = 1;
            if (sin->sin_addr.s_addr == htonl( INADDR_LOOPBACK ) && r->first_loop4 < 0) r->first_loop4 = i;
        }
        else if (ai->ai_family == AF_INET6)
        {
            const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)ai->ai_addr;
            r->v6++;
            if (r->v4) r->v6_after_v4 = 1;
            if (IN6_IS_ADDR_LOOPBACK( &sin6->sin6_addr ) && r->first_loop6 < 0) r->first_loop6 = i;
        }
    }
    freeaddrinfo( info );
}

static void check_own( const char *node )
{
    static const int families[] = { AF_UNSPEC, AF_INET, AF_INET6 };
    char what[512];
    struct result r;
    int f;

    for (f = 0; f < 3; f++)
    {
        int family = families[f];

        lookup( node, family, 0, &r );
        snprintf( what, sizeof(what), "\"%s\" %s answers within a second", node, family_name( family ) );
        check( !r.ret && r.ms < 1000, what );
        if (r.ret) continue;
        snprintf( what, sizeof(what), "\"%s\" %s lists only the family asked for", node, family_name( family ) );
        check( family == AF_UNSPEC || (family == AF_INET ? !r.v6 : !r.v4), what );
        if (family == AF_UNSPEC)
        {
            snprintf( what, sizeof(what), "\"%s\" AF_UNSPEC lists IPv6 before IPv4", node );
            check( !r.v6_after_v4, what );
        }
    }

    lookup( node, AF_UNSPEC, AI_NUMERICHOST, &r );
    snprintf( what, sizeof(what), "\"%s\" with AI_NUMERICHOST fails with WSAHOST_NOT_FOUND", node );
    check( r.ret == WSAHOST_NOT_FOUND && r.ms < 1000, what );
}

static void check_dns( const char *name, WORD type, const char *type_name )
{
    DNS_RECORDA *rec = NULL;
    DWORD start = GetTickCount(), ms;
    DNS_STATUS status;
    char what[512];
    int count = 0;

    status = DnsQuery_A( name, type, DNS_QUERY_STANDARD, NULL, (DNS_RECORD **)&rec, NULL );
    ms = GetTickCount() - start;
    if (!status)
    {
        DNS_RECORDA *r;
        for (r = rec; r; r = r->pNext) if (r->wType == type) count++;
        DnsRecordListFree( (DNS_RECORD *)rec, DnsFreeRecordList );
    }
    fprintf( out, "     DnsQuery_A(\"%s\", %s): %ld, %d records in %lu ms\n", name, type_name, status, count, ms );
    snprintf( what, sizeof(what), "DnsQuery_A \"%s\" %s answers within a second", name, type_name );
    check( ms < 1000, what );
}

int main( int argc, char **argv )
{
    char host[256], short_name[256], *dot, what[256];
    struct result r;
    WSADATA wsa;

    out = argc > 1 ? fopen( argv[1], "w" ) : stdout;
    if (!out) return 1;
    if (WSAStartup( MAKEWORD( 2, 2 ), &wsa )) return 1;
    if (gethostname( host, sizeof(host) ))
    {
        fprintf( out, "FAIL gethostname: %d\n", WSAGetLastError() );
        return 1;
    }
    fprintf( out, "     gethostname: %s\n", host );
    strcpy( short_name, host );
    if ((dot = strchr( short_name, '.' ))) *dot = 0;

    check_own( host );
    if (strcmp( short_name, host )) check_own( short_name );
    check_own( "" );

    lookup( host, AF_UNSPEC, AI_CANONNAME, &r );
    snprintf( what, sizeof(what), "\"%s\" with AI_CANONNAME carries a canonical name", host );
    check( !r.ret && r.has_canon, what );

    lookup( "localhost", AF_UNSPEC, 0, &r );
    check( !r.ret && r.first_loop6 == 0 && r.first_loop4 >= 1 && !r.v6_after_v4,
           "localhost AF_UNSPEC lists ::1, then 127.0.0.1" );
    lookup( "localhost", AF_INET, 0, &r );
    check( !r.ret && r.first_loop4 == 0 && !r.v6, "localhost AF_INET lists 127.0.0.1 only" );
    lookup( "localhost", AF_INET6, 0, &r );
    check( !r.ret && r.first_loop6 == 0 && !r.v4, "localhost AF_INET6 lists ::1 only" );
    lookup( "localhost", AF_UNSPEC, AI_NUMERICHOST, &r );
    check( r.ret == WSAHOST_NOT_FOUND, "localhost with AI_NUMERICHOST fails with WSAHOST_NOT_FOUND" );
    lookup( "127.0.0.1", AF_UNSPEC, AI_NUMERICHOST, &r );
    check( !r.ret && r.count >= 1 && r.first_loop4 == 0, "127.0.0.1 with AI_NUMERICHOST resolves" );

    check_dns( host, DNS_TYPE_A, "A" );
    check_dns( host, DNS_TYPE_AAAA, "AAAA" );

    fprintf( out, "%d failure(s)\n", failures );
    WSACleanup();
    return failures ? 1 : 0;
}
