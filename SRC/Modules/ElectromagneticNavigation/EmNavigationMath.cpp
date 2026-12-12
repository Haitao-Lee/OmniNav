#include "EmNavigationMath.h"

#include <Eigen/SVD>
#include <algorithm>
#include <cmath>

namespace EmNavigation {
std::optional<PivotFit> fitPivot(const std::vector<Eigen::Isometry3d>& poses) {
    if (poses.size() < 12 || poses.size() > 240) return {};
    Eigen::Matrix<double, Eigen::Dynamic, 6> a(3 * poses.size(), 6);
    Eigen::VectorXd b(a.rows());
    for (size_t i = 0; i < poses.size(); ++i) {
        if (!poses[i].matrix().allFinite()) return {};
        a.block<3, 3>(3 * i, 0) = poses[i].linear();
        a.block<3, 3>(3 * i, 3) = -Eigen::Matrix3d::Identity();
        b.segment<3>(3 * i) = -poses[i].translation();
    }
    const Eigen::JacobiSVD<Eigen::MatrixXd> svd(a, Eigen::ComputeThinU | Eigen::ComputeThinV);
    if (svd.singularValues()(5) < 0.02 * svd.singularValues()(0)) return {};
    const Eigen::Matrix<double, 6, 1> solution = svd.solve(b);
    const double rms = std::sqrt((a * solution - b).squaredNorm() / poses.size());
    if (!solution.allFinite() || !std::isfinite(rms)) return {};
    return PivotFit{solution.head<3>(), rms};
}

std::optional<RigidFit> fitRigid(const std::vector<Eigen::Vector3d>& source,
                                const std::vector<Eigen::Vector3d>& target) {
    if (source.size() != target.size() || source.size() < 4 || source.size() > 128) return {};
    Eigen::Vector3d from = Eigen::Vector3d::Zero(), to = Eigen::Vector3d::Zero();
    for (size_t i = 0; i < source.size(); ++i) {
        if (!source[i].allFinite() || !target[i].allFinite()) return {};
        for (size_t j = 0; j < i; ++j)
            if ((source[i] - source[j]).norm() < 1e-4 || (target[i] - target[j]).norm() < 1e-4)
                return {};
        from += source[i];
        to += target[i];
    }
    from /= static_cast<double>(source.size());
    to /= static_cast<double>(source.size());
    Eigen::Matrix3d cross = Eigen::Matrix3d::Zero();
    for (size_t i = 0; i < source.size(); ++i)
        cross += (source[i] - from) * (target[i] - to).transpose();

    const Eigen::JacobiSVD<Eigen::Matrix3d> svd(cross, Eigen::ComputeFullU | Eigen::ComputeFullV);
    // Require a non-degenerate 3D set; planar or mirrored pairs are not accepted.
    const auto& s = svd.singularValues();
    if (!(s(2) > std::max(1e-8, s(0) * 1e-4))) return {};
    const Eigen::Matrix3d rotation = svd.matrixV() * svd.matrixU().transpose();
    if (rotation.determinant() < 0) return {};
    Eigen::Isometry3d transform = Eigen::Isometry3d::Identity();
    transform.linear() = rotation;
    transform.translation() = to - rotation * from;
    double squared = 0;
    for (size_t i = 0; i < source.size(); ++i)
        squared += (transform * source[i] - target[i]).squaredNorm();
    const double rms = std::sqrt(squared / source.size());
    if (!transform.matrix().allFinite() || !std::isfinite(rms)) return {};
    return RigidFit{transform, rms};
}
}  // namespace EmNavigation
