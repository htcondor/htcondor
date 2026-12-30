#include "safe_paths.h"

int
main( int, char ** ) {
	try {
		std::filesystem::path foo("/tmp");
		std::filesystem::path bar("directory/file");
		auto expected = foo / bar;

		ConstrainingPath root("/tmp");
		SubPath relative("directory/file");
		auto extended = root / relative;

		fprintf( stdout, "PASS: %s = %s\n", extended.string().c_str(), expected.c_str() );
	} catch (...) {
		fprintf( stdout, "FAIL: exception raised during valid concatenation\n" );
	}

	try {
		ConstrainingPath root("tmp");
		fprintf( stdout, "FAIL: invalid root\n" );
	} catch ( const std::domain_error & e ) {
		fprintf( stdout, "PASS: invalid root threw domain error\n" );
	} catch (...) {
		fprintf( stdout, "FAIL: unexpected exception\n" );
	}

	try {
		ConstrainingPath root("/tmp");
		SubPath relative("directory/../../file");
		fprintf( stdout, "FAIL: invalid relative\n" );
	} catch ( const std::domain_error & e ) {
		fprintf( stdout, "PASS: invalid relative threw domain error\n" );
	} catch (...) {
		fprintf( stdout, "FAIL: unexpected exception\n" );
	}

	try {
		ConstrainingPath root("/tmp");
		auto extended = root / "../../file";
		fprintf( stdout, "FAIL: invalid implict extended\n" );
	} catch( const std::domain_error & e ) {
		fprintf( stdout, "PASS: invalid implicit extended threw domain error\n" );
	} catch (...) {
		fprintf( stdout, "FAIL: unexpected exception\n" );
	}

	return 0;
}
