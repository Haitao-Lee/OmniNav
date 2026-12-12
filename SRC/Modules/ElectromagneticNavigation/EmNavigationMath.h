#pragma once

#include <Eigen/Geometry>
#include <optional>
#include <vector>

namespace EmNavigation {
struct PivotFit {
    Eigen::Vector3d tipInProbe;
    double rms;
};

struct RigidFit {
    Eigen::Isometry3d targetFromSource;
    double rms;
};

std::optional<PivotFit> fitPivot(const std::vector<Eigen::Isometry3d>& poses);
std::optional<RigidFit> fitRigid(const std::vector<Eigen::Vector3d>& source,
                                const std::vector<Eigen::Vector3d>& target);
}  // namespace EmNavigation
