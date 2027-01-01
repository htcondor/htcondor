#include "safe_paths.h"

ConstrainingPath::ConstrainingPath(
    const std::filesystem::path & root
) : std::filesystem::path(root) {
    if(! this->is_absolute()) { throw std::domain_error("path is not absolute"); }
}


SubPath::SubPath(
    const std::filesystem::path & relative
) : std::filesystem::path(relative) {
    if(this->is_absolute()) { throw std::domain_error("path is absolute"); }
    for( const auto & component : * this ) {
        if( component == ".." ) {
            throw std::domain_error("path has ..");
        }
    }
}


ConstrainingPath operator / (
    const ConstrainingPath & lhs,
    const SubPath & rhs
) {
    auto root = (const std::filesystem::path &) lhs;
    auto relative = (const std::filesystem::path &) rhs;
    return (root / relative);
}


ConstrainingPath operator / (
    const ConstrainingPath & lhs,
    const std::filesystem::path & rhs
) {
    return (lhs / SubPath(rhs));
}
