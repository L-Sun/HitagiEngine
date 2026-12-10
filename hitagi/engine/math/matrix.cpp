module;
#if defined(USE_ISPC)
#include "ispc_math.hpp"
#endif  // USE_ISPC

export module math:matrix;
import std;
import utils;

import :vector;

export namespace hitagi::math {

template <typename T, unsigned D>
struct Matrix {
    using value_type = T;
    using RowVec     = Vector<T, D>;
    std::array<RowVec, D> data;

    Matrix()                             = default;
    Matrix(const Matrix&)                = default;
    Matrix(Matrix&&) noexcept            = default;
    Matrix& operator=(const Matrix&)     = default;
    Matrix& operator=(Matrix&&) noexcept = default;

    constexpr static Matrix zero() noexcept {
        return {utils::create_array<RowVec, D>(RowVec{0})};
    }

    constexpr static Matrix identity() noexcept {
        constexpr auto init_row = []<std::size_t I, std::size_t... J>(std::integral_constant<std::size_t, I>, std::index_sequence<J...>) -> RowVec {
            return RowVec{{static_cast<T>(I == J ? 1 : 0)...}};
        };
        return [init_row]<std::size_t... I>(std::index_sequence<I...>) {
            return Matrix(std::array<RowVec, D>{init_row(std::integral_constant<std::size_t, I>{}, std::make_index_sequence<D>{})...});
        }(std::make_index_sequence<D>{});
    }

    constexpr Matrix(std::initializer_list<RowVec> l) { std::move(l.begin(), l.end(), data.begin()); }
    constexpr Matrix(std::array<RowVec, D> a) : data{a} {}

    template <typename TT>
    Matrix(const TT* p) noexcept {
        for (unsigned i = 0; i < D; i++)
            for (unsigned j = 0; j < D; j++)
                data[i][j] = static_cast<T>(*p++);
    }

    Vector<T, D>&       operator[](unsigned row) { return data[row]; }
    const Vector<T, D>& operator[](unsigned row) const { return data[row]; }

    // TODO make a reference so that we can remove the `const`
    constexpr const Vector<T, D> col(unsigned index) const {
        Vector<T, D> result;
        for (unsigned i = 0; i < D; i++)
            result[i] = data[i][index];
        return result;
    }

    operator T*() noexcept { return &data[0][0]; }
    operator const T*() const noexcept { return static_cast<const T*>(&data[0][0]); }

    friend std::ostream& operator<<(std::ostream& out, const Matrix& mat) {
        return out << std::format("\n{}\n", mat);
    }

    constexpr bool operator==(const Matrix& rhs) const noexcept {
        for (unsigned row = 0; row < D; row++)
            if (data[row] != rhs[row])
                return false;
        return true;
    }

    // Matrix Operation
    constexpr Matrix operator+(const Matrix& rhs) const noexcept {
        Matrix result;
        for (unsigned row = 0; row < D; row++) result.data[row] = data[row] + rhs[row];
        return result;
    }

    constexpr Matrix operator-() const noexcept {
        Matrix result;
        for (unsigned row = 0; row < D; row++) result.data[row] = -data[row];
        return result;
    }
    constexpr Matrix operator-(const Matrix& rhs) const noexcept {
        Matrix result;
        for (unsigned row = 0; row < D; row++) result.data[row] = data[row] - rhs[row];
        return result;
    }
    constexpr Matrix operator*(const Matrix& rhs) const noexcept {
        Matrix result{};
        if constexpr (D == 4) {
            const auto& r0 = rhs.data[0];
            const auto& r1 = rhs.data[1];
            const auto& r2 = rhs.data[2];
            const auto& r3 = rhs.data[3];
            for (unsigned row = 0; row < 4; ++row) {
                const T a0 = data[row][0];
                const T a1 = data[row][1];
                const T a2 = data[row][2];
                const T a3 = data[row][3];
                auto&   o  = result.data[row];
                for (unsigned col = 0; col < 4; ++col) {
                    o[col] = a0 * r0[col] + a1 * r1[col] + a2 * r2[col] + a3 * r3[col];
                }
            }
        } else {
            for (unsigned row = 0; row < D; ++row) {
                for (unsigned col = 0; col < D; ++col) {
                    T sum{};
                    for (unsigned k = 0; k < D; ++k) sum += data[row][k] * rhs.data[k][col];
                    result.data[row][col] = sum;
                }
            }
        }
        return result;
    }

    constexpr Vector<T, D> operator*(const Vector<T, D>& rhs) const noexcept {
        Vector<T, D> result;
        if constexpr (D == 4) {
            for (unsigned row = 0; row < 4; ++row) {
                result[row] = data[row][0] * rhs[0] + data[row][1] * rhs[1] + data[row][2] * rhs[2] + data[row][3] * rhs[3];
            }
        } else {
            for (unsigned row = 0; row < D; row++) result[row] = dot(data[row], rhs);
        }
        return result;
    }
    constexpr Matrix operator*(const T& rhs) const noexcept {
        Matrix result;
        for (unsigned row = 0; row < D; row++) result[row] = data[row] * rhs;
        return result;
    }
    constexpr friend Matrix operator*(const T& lhs, const Matrix& rhs) noexcept { return rhs * lhs; }

    constexpr Matrix operator/(const T& rhs) const noexcept {
        Matrix result;
        for (unsigned row = 0; row < D; row++) result[row] = data[row] / rhs;
        return result;
    }

    constexpr Matrix& operator+=(const Matrix& rhs) noexcept {
        for (unsigned row = 0; row < D; row++) data[row] += rhs[row];
        return *this;
    }
    constexpr Matrix& operator-=(const Matrix& rhs) noexcept {
        for (unsigned row = 0; row < D; row++) data[row] -= rhs[row];
        return *this;
    }
    constexpr Matrix& operator*=(const T& rhs) noexcept {
        for (unsigned row = 0; row < D; row++) data[row] *= rhs;
        return *this;
    }
    constexpr Matrix& operator/=(const T& rhs) noexcept {
        for (unsigned row = 0; row < D; row++) data[row] /= rhs;
        return *this;
    }
    // Pairwise products; unlike the broadcast overload, both inputs have equal length.
    static auto mul_batch(std::span<const Matrix> lhs, std::span<const Matrix> rhs) -> std::pmr::vector<Matrix> {
        if (lhs.size() != rhs.size()) throw std::invalid_argument("Matrix batch sizes must match");
        std::pmr::vector<Matrix> result(lhs.size());
        if (lhs.empty()) return result;
#if defined(USE_ISPC)
        if constexpr (IspcAccelerable<T> && D <= std::numeric_limits<std::int32_t>::max()) {
            static_assert(sizeof(Matrix) == sizeof(T) * D * D);
            ispc::matrix_mult_batch(lhs.front(), rhs.front(), result.front(), D, lhs.size(), false);
            return result;
        }
#endif
        for (std::size_t i = 0; i < lhs.size(); ++i) result[i] = lhs[i] * rhs[i];
        return result;
    }

    // Broadcast this matrix over rhs. Storage is owned by the returned PMR vector.
    auto operator*(std::span<const Matrix> rhs) const -> std::pmr::vector<Matrix> {
        std::pmr::vector<Matrix> result(rhs.size());
        if (rhs.empty()) return result;
#if defined(USE_ISPC)
        if constexpr (IspcAccelerable<T> && D <= std::numeric_limits<std::int32_t>::max()) {
            static_assert(sizeof(Matrix) == sizeof(T) * D * D);
            ispc::matrix_mult_batch(*this, rhs.front(), result.front(), D, rhs.size(), true);
            return result;
        }
#endif
        for (std::size_t i = 0; i < rhs.size(); ++i) result[i] = *this * rhs[i];
        return result;
    }

#if defined(USE_ISPC)
    Matrix operator*(const Matrix& rhs) const noexcept
        requires (IspcAccelerable<T> && D == 4)
    {
        Matrix result;
        ispc::matrix4_mult(*this, rhs, result);
        return result;
    }

    Matrix operator+(const Matrix& rhs) const noexcept
        requires IspcAccelerable<T>
    {
        Matrix result{};
        ispc::vector_add(*this, rhs, result, D * D);
        return result;
    }
    Matrix operator-() const noexcept
        requires IspcAccelerable<T>
    {
        Matrix result;
        ispc::vector_inverse(*this, result, D * D);
        return result;
    }
    Matrix operator-(const Matrix& rhs) const noexcept
        requires IspcAccelerable<T>
    {
        Matrix result{};
        ispc::vector_sub(*this, rhs, result, D * D);
        return result;
    }
    Matrix operator*(const T& rhs) const noexcept
        requires IspcAccelerable<T>
    {
        Matrix result{};
        ispc::vector_mult(*this, rhs, result, D * D);
        return result;
    }
    Matrix operator/(const T& rhs) const noexcept
        requires IspcAccelerable<T>
    {
        Matrix result{};
        ispc::vector_div(*this, rhs, result, D * D);
        return result;
    }

    Matrix& operator+=(const Matrix& rhs) noexcept
        requires IspcAccelerable<T>
    {
        ispc::vector_add_assign(*this, rhs, D * D);
        return *this;
    }
    Matrix& operator-=(const Matrix& rhs) noexcept
        requires IspcAccelerable<T>
    {
        ispc::vector_sub_assign(*this, rhs, D * D);
        return *this;
    }
    Matrix& operator*=(const T& rhs) noexcept
        requires IspcAccelerable<T>
    {
        ispc::vector_mult_assign(*this, rhs, D * D);
        return *this;
    }
    Matrix& operator/=(const T& rhs) noexcept
        requires IspcAccelerable<T>
    {
        ispc::vector_div_assign(*this, rhs, D * D);
        return *this;
    }
#endif  // USE_ISPC
};

using mat3f = Matrix<float, 3>;
using mat4f = Matrix<float, 4>;
using mat8f = Matrix<float, 8>;

using mat3d = Matrix<double, 3>;
using mat4d = Matrix<double, 4>;
using mat8d = Matrix<double, 8>;

template <typename T, unsigned D>
Matrix<T, D> mul_by_element(const Matrix<T, D>& m1, const Matrix<T, D>& m2) {
    Matrix<T, D> result(0);
    for (unsigned row = 0; row < D; row++) result[row] = m1[row] * m2[row];
    return result;
}

template <typename T, unsigned D>
Matrix<T, D> transpose(const Matrix<T, D>& mat) {
    Matrix<T, D> result;
    for (unsigned row = 0; row < D; row++)
        for (unsigned col = 0; col < D; col++) result[col][row] = mat[row][col];

    return result;
}

template <typename T>
const T determinant(const Matrix<T, 3>& mat) {
    return mat[0][0] * (mat[1][1] * mat[2][2] - mat[2][1] * mat[1][2]) -
           mat[0][1] * (mat[1][0] * mat[2][2] - mat[1][2] * mat[2][0]) +
           mat[0][2] * (mat[1][0] * mat[2][1] - mat[1][1] * mat[2][0]);
}

template <typename T>
const T determinant(const Matrix<T, 4> mat) {
    return mat[0][3] * mat[1][2] * mat[2][1] * mat[3][0] - mat[0][2] * mat[1][3] * mat[2][1] * mat[3][0] -
           mat[0][3] * mat[1][1] * mat[2][2] * mat[3][0] + mat[0][1] * mat[1][3] * mat[2][2] * mat[3][0] +
           mat[0][2] * mat[1][1] * mat[2][3] * mat[3][0] - mat[0][1] * mat[1][2] * mat[2][3] * mat[3][0] -
           mat[0][3] * mat[1][2] * mat[2][0] * mat[3][1] + mat[0][2] * mat[1][3] * mat[2][0] * mat[3][1] +
           mat[0][3] * mat[1][0] * mat[2][2] * mat[3][1] - mat[0][0] * mat[1][3] * mat[2][2] * mat[3][1] -
           mat[0][2] * mat[1][0] * mat[2][3] * mat[3][1] + mat[0][0] * mat[1][2] * mat[2][3] * mat[3][1] +
           mat[0][3] * mat[1][1] * mat[2][0] * mat[3][2] - mat[0][1] * mat[1][3] * mat[2][0] * mat[3][2] -
           mat[0][3] * mat[1][0] * mat[2][1] * mat[3][2] + mat[0][0] * mat[1][3] * mat[2][1] * mat[3][2] +
           mat[0][1] * mat[1][0] * mat[2][3] * mat[3][2] - mat[0][0] * mat[1][1] * mat[2][3] * mat[3][2] -
           mat[0][2] * mat[1][1] * mat[2][0] * mat[3][3] + mat[0][1] * mat[1][2] * mat[2][0] * mat[3][3] +
           mat[0][2] * mat[1][0] * mat[2][1] * mat[3][3] - mat[0][0] * mat[1][2] * mat[2][1] * mat[3][3] -
           mat[0][1] * mat[1][0] * mat[2][2] * mat[3][3] + mat[0][0] * mat[1][1] * mat[2][2] * mat[3][3];
};

template <typename T>
Matrix<T, 3> inverse(const Matrix<T, 3>& mat) {
    T det = determinant(mat);
    if (det == 0) {
        std::print("[Math] Warning: the matrix is singular! Function will return a identity matrix!\n");
        return Matrix<T, 3>::identity();
    }
    T inv_det = static_cast<T>(1) / det;

    Matrix<T, 3> res{};
    res[0][0] = (mat[1][1] * mat[2][2] - mat[2][1] * mat[1][2]) * inv_det;
    res[0][1] = (mat[0][2] * mat[2][1] - mat[0][1] * mat[2][2]) * inv_det;
    res[0][2] = (mat[0][1] * mat[1][2] - mat[0][2] * mat[1][1]) * inv_det;
    res[1][0] = (mat[1][2] * mat[2][0] - mat[1][0] * mat[2][2]) * inv_det;
    res[1][1] = (mat[0][0] * mat[2][2] - mat[0][2] * mat[2][0]) * inv_det;
    res[1][2] = (mat[1][0] * mat[0][2] - mat[0][0] * mat[1][2]) * inv_det;
    res[2][0] = (mat[1][0] * mat[2][1] - mat[2][0] * mat[1][1]) * inv_det;
    res[2][1] = (mat[2][0] * mat[0][1] - mat[0][0] * mat[2][1]) * inv_det;
    res[2][2] = (mat[0][0] * mat[1][1] - mat[1][0] * mat[0][1]) * inv_det;
    return res;
}

template <typename T>
Matrix<T, 4> inverse(const Matrix<T, 4>& mat) {
    Matrix<T, 4> res{};
    const T*     m = static_cast<const T*>(mat);

    std::array<T, 16> inv{};
    T                 det;
    // clang-format off
    inv[0]  =  m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4]  = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8]  =  m[4] * m[9]  * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9]  * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1]  = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5]  =  m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9]  = -m[0] * m[9]  * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] =  m[0] * m[9]  * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2]  =  m[1] * m[6]  * m[15] - m[1] * m[7]  * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7]  - m[13] * m[3] * m[6];
    inv[6]  = -m[0] * m[6]  * m[15] + m[0] * m[7]  * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7]  + m[12] * m[3] * m[6];
    inv[10] =  m[0] * m[5]  * m[15] - m[0] * m[7]  * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7]  - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5]  * m[14] + m[0] * m[6]  * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6]  + m[12] * m[2] * m[5];
    inv[3]  = -m[1] * m[6]  * m[11] + m[1] * m[7]  * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9]  * m[2] * m[7]  + m[9]  * m[3] * m[6];
    inv[7]  =  m[0] * m[6]  * m[11] - m[0] * m[7]  * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8]  * m[2] * m[7]  - m[8]  * m[3] * m[6];
    inv[11] = -m[0] * m[5]  * m[11] + m[0] * m[7]  * m[9]  + m[4] * m[1] * m[11] - m[4] * m[3] * m[9]  - m[8]  * m[1] * m[7]  + m[8]  * m[3] * m[5];
    inv[15] =  m[0] * m[5]  * m[10] - m[0] * m[6]  * m[9]  - m[4] * m[1] * m[10] + m[4] * m[2] * m[9]  + m[8]  * m[1] * m[6]  - m[8]  * m[2] * m[5];
    // clang-format on

    det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];

    if (det == 0) {
        std::print("[Math] Warning: the matrix is singular! Function will return a identity matrix!\n");
        return Matrix<T, 4>::identity();
    }
    T inv_det = static_cast<T>(1) / det;

    for (unsigned i = 0; i < 16; i++) static_cast<T*>(res)[i] = inv[i] * inv_det;
    return res;
}

template <typename T, unsigned D>
void exchange_yz(Matrix<T, D>& matrix) {
    std::swap(matrix.data[1], matrix.data[2]);
}

template <typename T, unsigned D1, unsigned D2>
void shrink(Matrix<T, D1>& mat1, const Matrix<T, D2>& mat2) {
    static_assert(D1 < D2, "[Error] Target matrix order must smaller than source matrix order!");

    for (unsigned row = 0; row < D1; row++)
        for (unsigned col = 0; col < D1; col++) mat1[row][col] = mat2[row][col];
}

template <typename T, unsigned D>
Matrix<T, D> absolute(const Matrix<T, D>& a) {
    Matrix<T, D> res;
    for (unsigned row = 0; row < D; row++)
        for (unsigned col = 0; col < D; col++) res[row][col] = std::abs(a[row][col]);
    return res;
}

}  // namespace hitagi::math

template <typename T, unsigned D>
struct std::formatter<hitagi::math::Matrix<T, D>> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto           format(const hitagi::math::Matrix<T, D>& m, std::format_context& ctx) const {
        auto out = ctx.out();
        for (unsigned i = 0; i < D; ++i) {
            if (i > 0) out = std::format_to(out, ",\n");
            out = std::format_to(out, "{}", m.data[i]);
        }
        return out;
    }
};
