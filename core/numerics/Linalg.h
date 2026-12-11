#pragma once
// Small dense linear algebra used by the reconstruction engines.
#include <cstddef>
#include <vector>

namespace cw::la {

// Row-major dense square matrix helper.
struct Matrix {
    std::size_t n = 0;
    std::vector<double> v;
    explicit Matrix(std::size_t size = 0) : n(size), v(size * size, 0.0) {}
    double& operator()(std::size_t r, std::size_t c) { return v[r * n + c]; }
    double operator()(std::size_t r, std::size_t c) const { return v[r * n + c]; }
};

// Solve A x = b for symmetric positive (semi-)definite A by Cholesky factorisation.
// If the matrix is numerically singular, a tiny relative diagonal load is added and the
// attempt repeated (up to 6 times). Returns false if it still fails.
// 'loadUsed' reports the final relative diagonal loading (0 if none was needed).
bool solveSpd(Matrix A, std::vector<double>& b, double* loadUsed = nullptr);

} // namespace cw::la
