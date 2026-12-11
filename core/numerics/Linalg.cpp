#include "core/numerics/Linalg.h"

#include <cmath>

namespace cw::la {

namespace {
bool choleskyInPlace(Matrix& A) {
    const std::size_t n = A.n;
    for (std::size_t j = 0; j < n; ++j) {
        double d = A(j, j);
        for (std::size_t k = 0; k < j; ++k) d -= A(j, k) * A(j, k);
        if (!(d > 0.0) || !std::isfinite(d)) return false;
        const double l = std::sqrt(d);
        A(j, j) = l;
        for (std::size_t i = j + 1; i < n; ++i) {
            double s = A(i, j);
            for (std::size_t k = 0; k < j; ++k) s -= A(i, k) * A(j, k);
            A(i, j) = s / l;
        }
    }
    return true;
}
} // namespace

bool solveSpd(Matrix A, std::vector<double>& b, double* loadUsed) {
    const std::size_t n = A.n;
    if (b.size() != n) return false;
    if (n == 0) { if (loadUsed) *loadUsed = 0.0; return true; }
    double trace = 0.0;
    for (std::size_t i = 0; i < n; ++i) trace += A(i, i);
    const double meanDiag = trace / static_cast<double>(n);

    Matrix work = A;
    double load = 0.0;
    for (int attempt = 0; attempt <= 6; ++attempt) {
        work = A;
        if (load > 0.0)
            for (std::size_t i = 0; i < n; ++i) work(i, i) += load * meanDiag;
        if (choleskyInPlace(work)) {
            // forward: L y = b
            for (std::size_t i = 0; i < n; ++i) {
                double s = b[i];
                for (std::size_t k = 0; k < i; ++k) s -= work(i, k) * b[k];
                b[i] = s / work(i, i);
            }
            // backward: L^T x = y
            for (std::size_t ii = n; ii-- > 0;) {
                double s = b[ii];
                for (std::size_t k = ii + 1; k < n; ++k) s -= work(k, ii) * b[k];
                b[ii] = s / work(ii, ii);
            }
            if (loadUsed) *loadUsed = load;
            return true;
        }
        load = (load == 0.0) ? 1e-12 : load * 100.0;
    }
    return false;
}

} // namespace cw::la
