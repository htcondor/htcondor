#ifndef   _CONDOR_UTILS_PATHS_H
#define   _CONDOR_UTILS_PATHS_H

#include <filesystem>

class SubPath;

class ConstrainingPath : public std::filesystem::path {
	public:
		ConstrainingPath( const std::filesystem::path & root );

		friend ConstrainingPath operator / (
			const ConstrainingPath & lhs,
			const SubPath & rhs
		);

		friend ConstrainingPath operator / (
			const ConstrainingPath & lhs,
			const std::filesystem::path & rhs
		);
};

class SubPath : public std::filesystem::path {
	public:
		SubPath( const std::filesystem::path & relative );

		friend ConstrainingPath operator / (
			const ConstrainingPath & lhs,
			const SubPath & rhs
		);

		friend ConstrainingPath operator / (
			const ConstrainingPath & lhs,
			const std::filesystem::path & rhs
		);
};

#endif /* _CONDOR_UTILS_PATHS_H */
