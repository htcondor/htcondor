#include "condor_common.h"
#include "condor_debug.h"
#include "condor_config.h"

#include <filesystem>

#include "starter.h"
#include "safe_open.h"
#include "condor_uid.h"

#include "staging_directory.h"

// Convert a std::filesystem::path to a form that we can safely pass to printf("%s") on all platforms.
//  We can't safely use the .string() method of std::filesystem::path because it will throw on Windows file systems
//  when the path contains characters that cannot be converted to the current locale.  u8string() will not throw.
//  We cast because gcc thinks u8string.c_str() does not match %s (which is technially true, but ok in our case)
//  We use a macro rather than a function here because we need the u8string to stay in scope for the dprintf.
#define u8_c_str(p) (const char *)(p).u8string().c_str()

//
// Declare the different staging directory implementations.
//

class HardlinkStagingDirectory : public StagingDirectory {

	public:

		static bool usable();

		virtual std::error_code map( const std::filesystem::path & destination );

		virtual ~HardlinkStagingDirectory() = default;

	protected:

		HardlinkStagingDirectory(
			const std::filesystem::path & d,
			const std::string & c
		) : StagingDirectory(d, c) { }

		HardlinkStagingDirectory(
			const std::string & s
		) : StagingDirectory(s) { }

		virtual std::error_code entry_is_directory(
			const std::filesystem::path & sandbox,
			const std::filesystem::path & relative_path,
			const std::string & log_prefix
		);

		virtual std::error_code entry_is_file(
			const std::filesystem::path & sandbox,
			const std::filesystem::path & relative_path,
			const std::string & log_prefix
		);


	friend class StagingDirectoryFactory;
};


class BindMountStagingDirectory : public StagingDirectory {

	public:

		static  bool usable();

		virtual std::error_code  map( const std::filesystem::path & destination );

		virtual ~BindMountStagingDirectory() = default;

	protected:

		BindMountStagingDirectory(
			const std::filesystem::path & d,
			const std::string & c
		) : StagingDirectory(d, c) { }

		BindMountStagingDirectory(
			const std::string & s
		) : StagingDirectory(s) { }

		virtual std::error_code entry_is_directory(
			const std::filesystem::path & sandbox,
			const std::filesystem::path & relative_path,
			const std::string & log_prefix
		);

		virtual std::error_code entry_is_file(
			const std::filesystem::path & sandbox,
			const std::filesystem::path & relative_path,
			const std::string & log_prefix
		);


	friend class StagingDirectoryFactory;
};


class CopyStagingDirectory : public StagingDirectory {

	public:

		static bool usable();

		virtual std::error_code map( const std::filesystem::path & destination );

		virtual ~CopyStagingDirectory() = default;

	protected:

		CopyStagingDirectory(
			const std::filesystem::path & d,
			const std::string & c
		) : StagingDirectory(d, c) { }

		CopyStagingDirectory(
			const std::string & s
		) : StagingDirectory(s) { }

		virtual std::error_code entry_is_directory(
			const std::filesystem::path & sandbox,
			const std::filesystem::path & relative_path,
			const std::string & log_prefix
		);

		virtual std::error_code entry_is_file(
			const std::filesystem::path & sandbox,
			const std::filesystem::path & relative_path,
			const std::string & log_prefix
		);


	friend class StagingDirectoryFactory;
};


//
// Implement the StagingDirectoryFactory(), which decides at runtime which
// concrete StagingDirectory subclass we'll use.
//


StagingDirectoryFactory::StagingDirectoryFactory() {
	if( HardlinkStagingDirectory::usable() ) {
		this->typeToUse = StagingDirectoryType::Hardlink;
	} else if( BindMountStagingDirectory::usable() ) {
		this->typeToUse = StagingDirectoryType::BindMount;
	} else if( CopyStagingDirectory::usable() ) {
		this->typeToUse = StagingDirectoryType::Copy;
	}
}


std::unique_ptr<StagingDirectory>
StagingDirectoryFactory::make(
	const std::filesystem::path & directory,
	const std::string & catalogName
) const {
	// We neglected to protect `CommonInputCatalogs` (or `RequestedCatalogs`),
	// so a submitter may specify it.  We must therefore check for names which
	// traverse the filesystem and reject them.
	if(! isValidCatalogDirectoryName( catalogName )) {
		dprintf( D_ERROR, "StagingDirectoryFactory::make() called with invalid catalog directory name (%s); aborting.\n", catalogName.c_str() );
		return nullptr;
	}

	switch( this->typeToUse ) {
		case StagingDirectoryType::Hardlink: {
			auto * p = new HardlinkStagingDirectory( directory, catalogName );
			return std::unique_ptr<HardlinkStagingDirectory>(p);
		} break;

		case StagingDirectoryType::BindMount: {
			auto * p = new BindMountStagingDirectory( directory, catalogName );
			return std::unique_ptr<BindMountStagingDirectory>(p);
		} break;

		case StagingDirectoryType::Copy: {
			auto * p = new CopyStagingDirectory( directory, catalogName );
			return std::unique_ptr<CopyStagingDirectory>(p);
		} break;

		case StagingDirectoryType::MIN:
		case StagingDirectoryType::MAX:
		case StagingDirectoryType::INVALID: {
			dprintf( D_ALWAYS, "Invalid type-to-use in StagingDirectoryFactory::make().\n" );
			return nullptr;
		} break;
	}

	// Why does the compiler think this is necessary?
	return nullptr;
}


std::unique_ptr<StagingDirectory>
StagingDirectoryFactory::make(
	const std::string & stagingDirectory
) const {
	switch( this->typeToUse ) {
		case StagingDirectoryType::Hardlink: {
			auto * p = new HardlinkStagingDirectory( stagingDirectory );
			return std::unique_ptr<HardlinkStagingDirectory>(p);
		} break;

		case StagingDirectoryType::BindMount: {
			auto * p = new BindMountStagingDirectory( stagingDirectory );
			return std::unique_ptr<BindMountStagingDirectory>(p);
		} break;

		case StagingDirectoryType::Copy: {
			auto * p = new CopyStagingDirectory( stagingDirectory );
			return std::unique_ptr<CopyStagingDirectory>(p);
		} break;

		case StagingDirectoryType::MIN:
		case StagingDirectoryType::MAX:
		case StagingDirectoryType::INVALID: {
			dprintf( D_ALWAYS, "Invalid type-to-use in StagingDirectoryFactory::make().\n" );
			return nullptr;
		} break;
	}

	// Why does the compiler think this is necessary?
	return nullptr;
}


std::string
StagingDirectoryFactory::type() const {
    switch( this->typeToUse ) {
		case StagingDirectoryType::Hardlink: {
		    return "Hardlink";
		} break;

		case StagingDirectoryType::BindMount: {
		    return "BindMount";
		} break;

		case StagingDirectoryType::Copy: {
		    return "Copy";
		} break;

		case StagingDirectoryType::MIN:
		case StagingDirectoryType::MAX:
		case StagingDirectoryType::INVALID: {
			dprintf( D_ALWAYS, "Invalid type-to-use in StagingDirectoryFactory::type().\n" );
			return "None";
		} break;

		// Not sure I like this any better than the fall-thru I complained
		// about in the make() implementations.
		default: {
			dprintf( D_ALWAYS, "Unknown type-to-use in StagingDirectoryFactory::type().\n" );
			return "Unknown";
		} break;
	}
}


const std::error_code ec_true =  std::error_code(0, std::system_category());
const std::error_code ec_false = std::error_code(1, std::system_category());

//
// On Linux (and MacOS):
//
// This function (presently) creates
// 		$(EXECUTE)/dir_<pid>/staging/<internal_catalog_name>
// where  $(EXECUTE)/dir_<pid> is expected to already exist and be owned
// the user we'll run the job as.  The directories `staging` and
// `<internal_catalog_name> will be 0700 and owned by the user we'll run
// the job as.  This permissions/ownership pair protects the common files
// from snooping by other jobs in the same way we protect the job's
// uncommon files.  The directory `staging` must be traversable by that
// user so that file transfer works.
//
// (This function presently creates the staging directory in the "working
// directory" because at some point we'd like to be able to store common
// files in an LV, and that's where the LV is mounted.)
//
// See convertToStagingDirectory() for what we do after file tansfer
// completes but before we run the job; note that we may transfer multiple
// catalogs in the same starter.  Since we no longer chown `staging`,
// this function can run entirely at user privilege.
//
// On Windows, this function creates the same directory, but the permissions
// changes are no-ops and we skip the ownership changes.  This is consistent
// with our treatment of uncommon files on Windows.
//
std::error_code
createStagingDirectory( const std::filesystem::path & stagingDir ) {
	TemporaryPrivSentry tps(PRIV_USER);

	using std::filesystem::perms;
	// FIXME: We ignore this problem in a lot of places, but the parent_path()
	// of `a/b/` is `a/b`, not `a`.
	const std::filesystem::path & parentDir = stagingDir.parent_path();

	std::error_code errorCode;
	std::filesystem::create_directories( stagingDir, errorCode );
	if( errorCode ) {
		dprintf( D_ALWAYS, "Unable to create staging directory '%s', aborting: %s (%d)\n", u8_c_str(stagingDir), errorCode.message().c_str(), errorCode.value() );
		return errorCode;
	}

	std::filesystem::permissions(
		parentDir,
		perms::owner_read | perms::owner_write | perms::owner_exec,
		errorCode
	);
	if( errorCode ) {
		dprintf( D_ALWAYS, "Unable to set permissions on directory %s, aborting: %s (%d).\n", u8_c_str(parentDir), errorCode.message().c_str(), errorCode.value() );
		return errorCode;
	}

	std::filesystem::permissions(
		stagingDir,
		perms::owner_read | perms::owner_write | perms::owner_exec,
		errorCode
	);
	if( errorCode ) {
		dprintf( D_ALWAYS, "Unable to set permissions on directory %s, aborting: %s (%d).\n", u8_c_str(stagingDir), errorCode.message().c_str(), errorCode.value() );
		return errorCode;
	}

	return ec_true;
}


//
// Make each file 0444 and each directory (including the root) 0500.  This
// prevents jobs running as any user other than the one the transfer job ran
// as from accessing the files (because they don't have traversal permission),
// but means anyone who does can create readable hardlinks.  That doesn't
// prevent malfeasance if the transfer job user is re-used by another job,
// but it's not any worse than the situation for uncommon files.
//
std::error_code
convertToStagingDirectory(
	const std::filesystem::path & location
) {
	using std::filesystem::perms;
	std::error_code ec;


	TemporaryPrivSentry tps(PRIV_USER);

	dprintf( D_ZKM, "convertToStagingDirectory(): begin.\n" );

	if(! std::filesystem::is_directory( location, ec )) {
		dprintf( D_ALWAYS, "convertToStagingDirectory(): '%s' is not a directory, aborting.\n", u8_c_str(location) );
		if( ec.value() != 0 ) { return ec; }
		return ec_false;
	}

	std::filesystem::permissions(
		location,
		perms::owner_read | perms::owner_exec,
		ec
	);
	if( ec.value() != 0 ) {
		dprintf( D_ALWAYS, "convertToStagingDirectory(): Failed to set permissions on staging directory '%s': %s (%d)\n", u8_c_str(location), ec.message().c_str(), ec.value() );
		return ec;
	}

	std::filesystem::recursive_directory_iterator rdi(
		location, {}, ec
	);
	if( ec.value() != 0 ) {
		dprintf( D_ALWAYS, "convertToStagingDirectory(): Failed to construct recursive_directory_iterator(%s): %s (%d)\n", u8_c_str(location), ec.message().c_str(), ec.value() );
		return ec;
	}

	for( const auto & entry : rdi ) {
		if( entry.is_directory() ) {
			std::filesystem::permissions(
				entry.path(),
				perms::owner_read | perms::owner_exec,
				ec
			);
			if( ec.value() != 0 ) {
				dprintf( D_ALWAYS, "convertToStagingDirectory(): Failed to set permissions(%s): %s (%d)\n", u8_c_str(entry.path()), ec.message().c_str(), ec.value() );
				return ec;
			}
			continue;
		}
	#ifdef WINDOWS
		// FILE_ATTRIBUTE_NOT_CONTENT_INDEXED tell windows indexing code to skip the file
		DWORD attrs = FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_ATTRIBUTE_READONLY;
		if ( ! SetFileAttributesW(entry.path().c_str(), attrs)) {
			DWORD err = GetLastError();
			dprintf( D_ALWAYS, "Failed to SetFileAttributes(%s): %s (%d)\n", u8_c_str(entry.path()), GetLastErrorString(err), err );
			return {(int)err, std::system_category()};
		}
	#else
		std::filesystem::permissions(
			entry.path(),
			perms::owner_read | perms::group_read | perms::others_read,
			ec
		);
		if( ec.value() != 0 ) {
			dprintf( D_ALWAYS, "convertToStagingDirectory(): Failed to set permissions(%s): %s (%d)\n", u8_c_str(entry.path()), ec.message().c_str(), ec.value() );
			return ec;
		}
	#endif
	}

	dprintf( D_ZKM, "convertToStagingDirectory(): end.\n" );
	return ec_true;
}


bool
check_permissions(
	const std::filesystem::path & l,
	const std::filesystem::perms p
) {
	std::error_code ec;
	auto status = std::filesystem::status( l, ec );
	if( ec.value() != 0 ) {
		dprintf( D_ALWAYS, "check_permissions(): status(%s) failed: %s (%d)\n", u8_c_str(l), ec.message().c_str(), ec.value() );
		return false;
	}
#ifdef WINDOWS
	// linux style permission check is meaningless on Windows.
	dprintf( D_ZKM, "check_permissions(%s): perms=0x%0x desired=0x%0x\n", u8_c_str(l), status.permissions(), p);
	return true;
#else
	auto permissions = status.permissions();
	return permissions == p;
#endif
}


std::error_code
StagingDirectory::map_impl(
	const std::filesystem::path & location,
	const std::filesystem::path & sandbox,
	const std::string & log_prefix
) {

	using std::filesystem::perms;
	std::error_code ec;

	dprintf( D_ZKM, "%s: begin.\n", log_prefix.c_str() );

	// We must be root (or the user the common files were transferred by) to
	// traverse into the staging directory, which includes listing its
	// contents, checking the permissions on its files, reading from those
	// files, or even seeing if the directory exists all (if we're
	// not running in STARTER_NESTED_SCRATCH mode).
	TemporaryPrivSentry tps(PRIV_ROOT);

	if(! std::filesystem::is_directory( sandbox, ec )) {
		dprintf( D_ALWAYS, "%s: sandbox '%s' is not a directory, aborting.\n", log_prefix.c_str(), u8_c_str(sandbox) );
		if( ec.value() != 0 ) { return ec; }
		return ec_false;
	}

	if(! std::filesystem::is_directory( location, ec )) {
		dprintf( D_ALWAYS, "%s: location '%s' is not a directory, aborting.\n", log_prefix.c_str(), u8_c_str(location) );
		if( ec.value() != 0 ) { return ec; }
		return ec_false;
	}

	if(! check_permissions( location, perms::owner_read | perms::owner_exec )) {
		dprintf( D_ALWAYS, "%s: '%s' has the wrong permissions, aborting.\n", log_prefix.c_str(), u8_c_str(location) );
		return ec_false;
	}


	std::filesystem::recursive_directory_iterator rdi(
		location, {}, ec
	);
	if( ec.value() != 0 ) {
		dprintf( D_ALWAYS, "%s: Failed to construct recursive_directory_iterator(%s): %s (%d)\n", log_prefix.c_str(), u8_c_str(location), ec.message().c_str(), ec.value()
		);
		return ec;
	}

	for( const auto & entry : rdi ) {
		// dprintf( D_ZKM, "%s: '%s'\n", log_prefix.c_str(), u8_c_str(entry.path()) );
		auto relative_path = entry.path().lexically_relative(location);
		// dprintf( D_ZKM, "%s: '%s'\n", log_prefix.c_str(), u8_c_str(relative_path) );

		if( entry.is_directory() ) {
			if(! check_permissions( entry, perms::owner_read | perms::owner_exec )) {
				dprintf( D_ALWAYS, "%s: '%s' has the wrong permissions, aborting.\n", log_prefix.c_str(), u8_c_str(location) );
				return ec_false;
			}

			ec = this->entry_is_directory( sandbox, relative_path, log_prefix );
			if( ec.value() != 0 ) {
				// entry_is_directory() already reported the problem.
				return ec;
			}

			continue;
		} else {
			if(! check_permissions( entry, perms::owner_read | perms::group_read | perms::others_read )) {
				dprintf( D_ALWAYS, "%s: '%s' has the wrong permissions, aborting.\n", log_prefix.c_str(), u8_c_str(location) );
				return ec_false;
			}

			ec = this->entry_is_file( sandbox, relative_path, log_prefix );
			if( ec.value() != 0 ) {
			    // entry_is_file() already reported the problem.
			    return ec;
			}


			dprintf( D_TEST, "Mapped common file '%s'\n", u8_c_str(relative_path) );
		}
	}


	dprintf( D_ZKM, "%s: end.\n", log_prefix.c_str() );
	return ec_true;
}


std::error_code
HardlinkStagingDirectory::entry_is_directory(
	const std::filesystem::path & sandbox,
	const std::filesystem::path & relative_path,
	const std::string & log_prefix
) {
	std::error_code ec;

	auto dir = sandbox / relative_path;
	std::filesystem::create_directory( dir, ec );
	switch( ec.value() ) {
		case 0:
			break;

		case EEXIST:
			dprintf( D_ALWAYS, "%s: Not creating existing directory (%s)\n", log_prefix.c_str(), u8_c_str(stagingDir/relative_path) );
			break;

		default:
			dprintf( D_ALWAYS, "%s: Failed to create_directory(%s): %s (%d)\n", log_prefix.c_str(), u8_c_str(dir), ec.message().c_str(), ec.value() );
			return ec;
	}
	dprintf( D_TEST, "Created mapped directory '%s'\n", u8_c_str(relative_path) );

#ifdef WINDOWS
	// See comment in createStagingDirectory().
#else
	int rv = lchown( dir.c_str(), get_user_uid(), get_user_gid() );
	if( rv != 0 ) {
		dprintf( D_ALWAYS, "%s: Unable to change owner of common input directory, aborting: %s (%d)\n", log_prefix.c_str(), strerror(errno), errno );
		return std::error_code(errno, std::system_category());
	}
#endif

    return ec_true;
}


std::error_code
HardlinkStagingDirectory::entry_is_file(
	const std::filesystem::path & sandbox,
	const std::filesystem::path & relative_path,
	const std::string & log_prefix
) {
    std::error_code ec;

	std::filesystem::create_hard_link(
		stagingDir/relative_path, sandbox/relative_path, ec
	);
	switch( ec.value() ) {
		case 0:
			break;

		case EEXIST:
			dprintf( D_ALWAYS, "%s: Not hardlinking over existing file (%s)\n", log_prefix.c_str(), u8_c_str(stagingDir/relative_path) );
			break;

		default:
			dprintf( D_ALWAYS, "%s: Failed to create_hard_link(%s, %s): %s (%d)\n", log_prefix.c_str(), u8_c_str(stagingDir/relative_path), u8_c_str(sandbox/relative_path), ec.message().c_str(), ec.value() );
			return ec;
	}

#ifdef WINDOWS
	// See comment in createStagingDirectory().
#else
	int rv = lchown( (stagingDir/relative_path).c_str(), get_user_uid(), get_user_gid() );
	if( rv != 0 ) {
		dprintf( D_ALWAYS, "%s: Unable to change owner of common input file hardlink, aborting: %s (%d)\n", log_prefix.c_str(), strerror(errno), errno );
		return std::error_code(errno, std::system_category());
	}
#endif

    return ec_true;
}


std::error_code
CopyStagingDirectory::entry_is_directory(
	const std::filesystem::path & sandbox,
	const std::filesystem::path & relative_path,
	const std::string & log_prefix
) {
	std::filesystem::path dir = sandbox/relative_path;

	std::error_code ec;
	std::filesystem::create_directory( dir, ec );
	switch( ec.value() ) {
		case 0:
			break;
		case EEXIST:
			dprintf( D_ALWAYS, "%s: Not creating existing directory (%s)\n", log_prefix.c_str(), u8_c_str(stagingDir/relative_path) );
			break;
		default:
			dprintf( D_ALWAYS, "%s: Failed to create_directory(%s): %s (%d)\n", log_prefix.c_str(), u8_c_str(dir), ec.message().c_str(), ec.value() );
			return ec;
	}
	dprintf( D_TEST, "Created mapped directory '%s'\n", u8_c_str(relative_path) );

#ifdef WINDOWS
	// See comment in createStagingDirectory().
#else
	int rv = lchown( dir.c_str(), get_user_uid(), get_user_gid() );
	if( rv != 0 ) {
		dprintf( D_ALWAYS, "%s: Unable to change owner of common input directory, aborting: %s (%d)\n", log_prefix.c_str(), strerror(errno), errno );
		return std::error_code(errno, std::system_category());
	}
#endif

	return ec_true;
}


std::error_code
CopyStagingDirectory::entry_is_file(
	const std::filesystem::path & sandbox,
	const std::filesystem::path & relative_path,
	const std::string & log_prefix
) {
	std::error_code ec;

	std::filesystem::copy(
		stagingDir / relative_path, sandbox / relative_path,
		std::filesystem::copy_options::copy_symlinks,
		ec
	);
	switch( ec.value() ) {
		case 0:
			break;

		case EEXIST:
			dprintf( D_ALWAYS,
				"%s: Did not copy %s to %s: %s (%d)\n", log_prefix.c_str(),
				u8_c_str(stagingDir / relative_path),
				u8_c_str(sandbox / relative_path),
				ec.message().c_str(), ec.value()
			);
			break;

		default:
			dprintf( D_ALWAYS,
				"%s: Failed to copy %s to %s: %s (%d)\n", log_prefix.c_str(),
				u8_c_str(stagingDir / relative_path),
				u8_c_str(sandbox / relative_path),
				ec.message().c_str(), ec.value()
			);
			return ec;
	}

	return ec_true;
}


#if defined(LINUX)
#include <sys/mount.h>


std::error_code
bindMountContentsOfDirectoryInto(
	const std::filesystem::path & location,
	const std::filesystem::path & sandbox
) {
	using std::filesystem::perms;
	std::error_code ec;

	dprintf( D_ZKM, "bindMountContentsOfDirectoryInto(): begin.\n" );

	// We must be root (or the user the common files were transferred by) to
	// traverse into the staging directory, which includes listing its
	// contents, checking the permissions on its files, creating hardlinks
	// to its files, or even seeing if the directory exists all (if we're
	// not running in STARTER_NESTED_SCRATCH mode).
	TemporaryPrivSentry tps(PRIV_ROOT);

	if(! std::filesystem::is_directory( sandbox, ec )) {
		dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): '%s' is not a directory, aborting.\n", u8_c_str(sandbox) );
		if( ec.value() != 0 ) { return ec; }
		return ec_false;
	}

	if(! std::filesystem::is_directory( location, ec )) {
		dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): '%s' is not a directory, aborting.\n", u8_c_str(location) );
		if( ec.value() != 0 ) { return ec; }
		return ec_false;
	}

	if(! check_permissions( location, perms::owner_read | perms::owner_exec )) {
		dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): '%s' has the wrong permissions, aborting.\n", u8_c_str(location) );
		return ec_false;
	}


	// Like symlinks but not hardlinks, bind mounts can be directories, so
	// we only need to map the top level of the staging directory.
	std::filesystem::directory_iterator di(
		location, {}, ec
	);
	if( ec.value() != 0 ) {
		dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): Failed to construct recursive_directory_iterator(%s): %s (%d)\n", u8_c_str(location), ec.message().c_str(), ec.value() );
		return ec;
	}

	for( const auto & entry : di ) {
		// dprintf( D_ZKM, "bindMountContentsOfDirectoryInto(): '%s'\n", u8_c_str(entry.path()) );
		auto relative_path = entry.path().lexically_relative(location);
		// dprintf( D_ZKM, "bindMountContentsOfDirectoryInto(): '%s'\n", u8_c_str(relative_path) );

		auto target = sandbox / relative_path;
		if( std::filesystem::exists( target ) ) {
			dprintf( D_ZKM, "bindMountContentsOfDirectoryInto(): ignoring %s because it already exists in the target\n", u8_c_str(relative_path) );
			continue;
		}

		// A bind mount is over a particular dirent, just like any other mount.
		if( entry.is_directory() ) {
			if(! check_permissions( entry, perms::owner_read | perms::owner_exec )) {
				dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): '%s' has the wrong permissions, aborting.\n", u8_c_str(location) );
				return ec_false;
			}

			std::filesystem::create_directory( target, ec );
			if( ec.value() != 0 ) {
				dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): Failed to create_directory(%s): %s (%d)\n", u8_c_str(target), ec.message().c_str(), ec.value() );
				return ec;
			}

			dprintf( D_TEST, "Created mapped directory '%s'\n", u8_c_str(relative_path) );
		} else {
			if(! check_permissions( entry, perms::owner_read | perms::group_read | perms::others_read )) {
				dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): '%s' has the wrong permissions, aborting.\n", u8_c_str(location) );
				return ec_false;
			}

			int fd = safe_create_keep_if_exists(
				target.c_str(),
				O_RDONLY
			);
			if( fd == -1 ) {
				dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): Failed to touch(%s): %s (%d)\n", u8_c_str(target), strerror(errno), errno );
				return ec_false;
			}
			close(fd);

			dprintf( D_TEST, "Mapped common file '%s'\n", u8_c_str(relative_path) );
		}


		//
		// For whatever reason, the man page says that bind mounts can't be
		// read-only for the first time around; you have to mount it and
		// then remount it.
		//

		int rv = mount(
			entry.path().c_str(),
			target.c_str(),
			NULL, MS_BIND, NULL
		);
		if( rv != 0 ) {
			dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): failed to mount( %s, %s, NULL, MS_BIND, NULL ): %s (%d)\n", u8_c_str(entry.path()), u8_c_str(target), strerror(errno), errno );
			return std::error_code(errno, std::system_category());
		}

		rv = mount(
			entry.path().c_str(),
			target.c_str(),
			NULL, MS_REMOUNT | MS_BIND | MS_RDONLY, NULL
		);
		if( rv != 0 ) {
			dprintf( D_ALWAYS, "bindMountContentsOfDirectoryInto(): failed to mount( %s, %s, NULL, MS_REMOUNT | MS_BIND MS_READONLY, NULL ): %s (%d)\n", u8_c_str(entry.path()), u8_c_str(target), strerror(errno), errno );
			return std::error_code(errno, std::system_category());
		}
	}


	dprintf( D_ZKM, "bindMountContentsOfDirectoryInto(): end.\n" );
	return ec_true;
}


#else /* LINUX */


std::error_code
bindMountContentsOfDirectoryInto(
	[[maybe_unused]] const std::filesystem::path & location,
	[[maybe_unused]] const std::filesystem::path & sandbox
) {
	return ec_false;
}


#endif /* LINUX */
//
// The platform-specific code ends here.
//


//
// Define StagingDirectory.
//

std::error_code
StagingDirectory::create() {
	return createStagingDirectory( this->path() );
}


std::error_code
StagingDirectory::modify() {
	return convertToStagingDirectory( this->path() );
}


//
// Define HardLinkStagingDirectory.
//

std::error_code
HardlinkStagingDirectory::map( const std::filesystem::path & destination ) {
    return map_impl( this->path(), destination, "HardlinkStagingDirectory::map()" );
}


bool
HardlinkStagingDirectory::usable() {
	bool forbidden = param_boolean( "FORBID_HARDLINK_MAPPING", false );
	bool allowed = ! param_boolean( "STARTD_ENFORCE_DISK_LIMITS", false );

	return (! forbidden) && allowed;
}


//
// Define BindMountStagingDirectory.
//

std::error_code
BindMountStagingDirectory::entry_is_directory(
	const std::filesystem::path & /* sandbox */,
	const std::filesystem::path & /* relative_path */,
	const std::string & /* log_prefix */
) {
	return ec_false;
}


std::error_code
BindMountStagingDirectory::entry_is_file(
	const std::filesystem::path & /* sandbox */,
	const std::filesystem::path & /* relative_path */,
	const std::string & /* log_prefix */
) {
	return ec_false;
}


std::error_code
BindMountStagingDirectory::map( const std::filesystem::path & destination ) {
    return bindMountContentsOfDirectoryInto( this->path(), destination );
}


bool
BindMountStagingDirectory::usable() {
#if defined(LINUX)
	bool forbidden = param_boolean( "FORBID_BINDMOUNT_MAPPING", false );
	bool allowed = param_boolean( "ALLOW_LVS_TO_BIND_MOUNT_COMMON_FILES", false );

	return (! forbidden) && allowed;
#else /* LINUX */
    return false;
#endif /* LINUX */
}


//
// Define CopyStagingDirectory.
//

std::error_code
CopyStagingDirectory::map( const std::filesystem::path & destination ) {
	return map_impl( this->path(), destination, "CopyStagingDirectory()" );
}


bool
CopyStagingDirectory::usable() {
	bool forbidden = param_boolean( "FORBID_COPY_MAPPING", false );
	bool allowed = true;

	return (! forbidden) && allowed;
}
