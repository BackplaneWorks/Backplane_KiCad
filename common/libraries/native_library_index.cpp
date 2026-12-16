// SPDX-License-Identifier: GPL-3.0-or-later

#include <libraries/native_library_index.h>

#ifdef KICAD_INDEX_SHA256
#include <algorithm>
#include <filesystem>
#include <memory>
#include <openssl/evp.h>
#include <sys/stat.h>
#include <unistd.h>
#include <build_version.h>
#include <paths.h>

namespace
{
struct DIGEST
{
    std::unique_ptr<EVP_MD_CTX, decltype( &EVP_MD_CTX_free )> ctx{ EVP_MD_CTX_new(), EVP_MD_CTX_free };
    bool ok = ctx && EVP_DigestInit_ex( ctx.get(), EVP_sha256(), nullptr ) == 1;

    void add( std::string_view bytes )
    {
        uint64_t size = bytes.size();
        ok = ok && EVP_DigestUpdate( ctx.get(), &size, sizeof( size ) ) == 1
                && EVP_DigestUpdate( ctx.get(), bytes.data(), bytes.size() ) == 1;
    }

    std::string finish()
    {
        unsigned char bytes[EVP_MAX_MD_SIZE];
        unsigned len = 0;

        if( !ok || !EVP_DigestFinal_ex( ctx.get(), bytes, &len ) || len != 32 )
            return {};

        std::string hex;
        hex.reserve( 64 );

        for( unsigned i = 0; i < len; ++i )
        {
            hex += "0123456789abcdef"[bytes[i] >> 4];
            hex += "0123456789abcdef"[bytes[i] & 15];
        }

        return hex;
    }
};


std::string stamp( const struct stat& s )
{
    DIGEST d;
    auto add = [&]( const auto& v ) { d.add( { reinterpret_cast<const char*>( &v ), sizeof( v ) } ); };
    add( s.st_dev );
    add( s.st_ino );
    add( s.st_size );
    add( s.st_mtim.tv_sec );
    add( s.st_mtim.tv_nsec );
    add( s.st_ctim.tv_sec );
    add( s.st_ctim.tv_nsec );
    return d.finish();
}


bool readFile( const wxString& path, std::string& bytes, std::string* aStamp = nullptr )
{
    struct stat s;
    std::unique_ptr<FILE, decltype( &fclose )> file( wxFopen( path, "rb" ), fclose );

    if( !file || fstat( fileno( file.get() ), &s ) || !S_ISREG( s.st_mode )
        || s.st_size < 1 || s.st_size > 128 * 1024 * 1024 )
        return false;

    if( aStamp )
        *aStamp = stamp( s );

    bytes.resize( s.st_size );
    return fread( bytes.data(), 1, bytes.size(), file.get() ) == bytes.size();
}
} // namespace
#endif


NATIVE_LIBRARY_INDEX::NATIVE_LIBRARY_INDEX( const wxString& aPath ) : path( aPath )
{
}


bool NATIVE_LIBRARY_INDEX::ScanSymbols( const std::atomic<bool>& aCancelled )
{
#ifdef KICAD_INDEX_SHA256
    thread_local std::string buffer;

    if( !readFile( path, buffer, &m_stamp ) || !Current( path ) )
        return false;

    // Recognize only the canonical writer's top-level records. The digest
    // covers every byte including nesting, escaping and field values. A
    // structural or semantic edit invalidates it even if the names agree.
    std::string_view bytes( buffer );
    std::string_view prefix = "\n\t(symbol \"";

    if( bytes.find( prefix ) == bytes.npos )
        prefix = "\n  (symbol \"";

    if( !bytes.starts_with( "(kicad_symbol_lib" ) )
        return false;

    DIGEST d;
    d.add( bytes );

    for( size_t i = 0; ( i = bytes.find( prefix, i ) ) != bytes.npos; )
    {
        if( aCancelled.load() )
            return false;

        i += prefix.size();
        size_t end = bytes.find( '"', i );

        if( end == bytes.npos || end == i || bytes.substr( i, end - i ).find( '\\' ) != bytes.npos )
            return false;

        names.emplace_back( wxString::FromUTF8( bytes.data() + i, end - i ) );
        i = end;
    }

    std::sort( names.begin(), names.end() );
    m_digest = d.finish();
    return !names.empty() && !aCancelled.load() && matches();
#else
    return false;
#endif
}


bool NATIVE_LIBRARY_INDEX::ScanFootprints( std::map<wxString, std::string>& aFiles,
                                           const std::atomic<bool>& aCancelled )
{
#ifdef KICAD_INDEX_SHA256
    DIGEST d;
    names.reserve( aFiles.size() );

    for( auto& [name, bytes] : aFiles )
    {
        // The native footprint cache always keys entries by filename.
        if( aCancelled.load() || !readFile( path + "/" + name + ".kicad_mod", bytes )
            || !bytes.starts_with( "(footprint " ) )
            return false;

        names.push_back( name );
        d.add( name.ToStdString( wxConvUTF8 ) );
        d.add( bytes );
    }

    m_digest = d.finish();
    return !names.empty() && !aCancelled.load() && matches();
#else
    return false;
#endif
}


bool NATIVE_LIBRARY_INDEX::Current( const wxString& aPath ) const
{
#ifdef KICAD_INDEX_SHA256
    struct stat s;
    return aPath == path && !m_stamp.empty() && stat( path.fn_str(), &s ) == 0 && stamp( s ) == m_stamp;
#else
    return false;
#endif
}


bool NATIVE_LIBRARY_INDEX::matches()
{
#ifdef KICAD_INDEX_SHA256
    if( m_digest.empty() )
        return false;

    DIGEST key;
    key.add( path.ToStdString( wxConvUTF8 ) );
    std::string id = key.finish();

    if( id.empty() )
        return false;

    DIGEST d;
    d.add( "native-index-v1" );
    d.add( GetBuildVersion().ToStdString( wxConvUTF8 ) );
    d.add( id );
    d.add( m_digest );

    for( const wxString& name : names )
        d.add( name.ToStdString( wxConvUTF8 ) );

    m_digest = d.finish();
    m_receipt = std::string( PATHS::GetUserCachePath().fn_str() ) + "native-index/" + id;

    if( m_digest.empty() )
        return false;

    std::unique_ptr<FILE, decltype( &fclose )> file( fopen( m_receipt.c_str(), "rb" ), fclose );
    char saved[65];
    return file && fread( saved, 1, sizeof( saved ), file.get() ) == m_digest.size()
           && !ferror( file.get() ) && m_digest == std::string_view( saved, m_digest.size() );
#else
    return false;
#endif
}


void NATIVE_LIBRARY_INDEX::Confirm( const wxArrayString& aParsed ) const
{
#ifdef KICAD_INDEX_SHA256
    if( m_receipt.empty() || m_digest.empty()
        || !std::equal( names.begin(), names.end(), aParsed.begin(), aParsed.end() ) )
        return;

    // A failed or concurrent write can only cause a future cache miss.
    std::error_code ec;
    std::filesystem::create_directories( std::filesystem::path( m_receipt ).parent_path(), ec );

    if( ec )
        return;

    std::string tmp = m_receipt + ".XXXXXX";
    int fd = mkstemp( tmp.data() );

    if( fd < 0 )
        return;

    bool ok = write( fd, m_digest.data(), m_digest.size() ) == ssize_t( m_digest.size() );

    if( close( fd ) || !ok || rename( tmp.c_str(), m_receipt.c_str() ) != 0 )
        unlink( tmp.c_str() );
#endif
}
