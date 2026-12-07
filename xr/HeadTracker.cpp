#include "xr/HeadTracker.h"
#include <fstream>

// Коэффициенты как в XrealTrack (F:\workspace\xreal\README.md, п. 3.4).
static constexpr float kKp = 0.5f, kKi = 0.01f, kIntegMax = 0.02f;
static constexpr float kStillVarStart = 3e-5f, kStillMeanStep = 0.002f;   // первичная калибровка (на столе)
static constexpr float kStillVarRun = 1e-4f;                               // уточнение на ходу

static XMVECTOR V(const XMFLOAT3& v) { return XMLoadFloat3(&v); }
static XMVECTOR Q(const XMFLOAT4& q) { return XMLoadFloat4(&q); }

// Кратчайший поворот, переводящий направление a в b.
static XMVECTOR FromTo(XMVECTOR a, XMVECTOR b) {
    a = XMVector3Normalize(a); b = XMVector3Normalize(b);
    XMVECTOR axis = XMVector3Cross(a, b);
    float d = std::clamp(XMVectorGetX(XMVector3Dot(a, b)), -1.0f, 1.0f);
    if (XMVectorGetX(XMVector3LengthSq(axis)) < 1e-10f)
        return d > 0 ? XMQuaternionIdentity() : XMQuaternionRotationAxis(XMVectorSet(1, 0, 0, 0), XM_PI);
    return XMQuaternionRotationAxis(XMVector3Normalize(axis), std::acos(d));
}
// Гамильтоново произведение a·b (сначала b, потом a). XMQuaternionMultiply(x, y) = y·x.
static XMVECTOR Mul(XMVECTOR a, XMVECTOR b) { return XMQuaternionMultiply(b, a); }
static float YawOf(XMVECTOR q) {
    XMFLOAT4 f; XMStoreFloat4(&f, q);
    return std::atan2(2 * (f.w * f.y + f.x * f.z), 1 - 2 * (f.x * f.x + f.y * f.y));
}

void HeadTracker::SetBiasFile(const fs::path& p) {
    std::lock_guard lk(m_mx);
    m_biasFile = p;
    std::ifstream f(p);
    float x, y, z; char c1, c2;
    if (f >> x >> c1 >> y >> c2 >> z) { m_bias = { x, y, z }; LOGI("[head] смещение гироскопа из файла: %.5f %.5f %.5f", x, y, z); }
}

void HeadTracker::SaveBias() {
    if (m_biasFile.empty()) return;
    std::ofstream f(m_biasFile);
    f.imbue(std::locale::classic());
    f << m_bias.x << ';' << m_bias.y << ';' << m_bias.z;
}

void HeadTracker::Reset() {
    std::lock_guard lk(m_mx);
    m_q = { 0, 0, 0, 1 }; m_ref = { 0, 0, 0, 1 };
    m_integ = {}; m_lastW = {}; m_init = false; m_prevTs = 0;
    m_upSum = {}; m_upN = 0; m_wSum = m_wSq = {}; m_wN = 0; m_quietMeans.clear();
}

void HeadTracker::Push(const ImuSample& s) {
    std::lock_guard lk(m_mx);
    XMVECTOR acc = V(s.acc), gyro = V(s.gyro);
    // Начальная ориентация: «вверх» датчика по среднему акселерометру за ~50 мс.
    if (!m_init) {
        XMStoreFloat3(&m_upSum, XMVectorAdd(V(m_upSum), acc));
        if (++m_upN < 50) { m_prevTs = s.tUs; return; }
        XMStoreFloat4(&m_q, FromTo(V(m_upSum), XMVectorSet(0, 1, 0, 0)));
        m_init = true;
        // «Вперёд» — куда очки смотрят при старте.
        XMStoreFloat4(&m_ref, XMQuaternionRotationAxis(XMVectorSet(0, 1, 0, 0), YawOf(Q(m_q))));
    }
    float dt = m_prevTs ? (float)((int64_t)(s.tUs - m_prevTs) / 1e6) : 0.0f;
    m_prevTs = s.tUs;
    if (dt <= 0 || dt > 0.05f) return;

    // Смещение гироскопа: окна по 250 отсчётов. Первичная калибровка — 8 «тихих» окон
    // подряд с устойчивым средним (как XrealTrack на столе); дальше — подтягивание
    // смещения к среднему тихих окон (шаг 5 %).
    XMStoreFloat3(&m_wSum, XMVectorAdd(V(m_wSum), gyro));
    XMStoreFloat3(&m_wSq, XMVectorAdd(V(m_wSq), XMVectorMultiply(gyro, gyro)));
    if (++m_wN >= 250) {
        XMVECTOR mean = XMVectorScale(V(m_wSum), 1.0f / m_wN);
        XMVECTOR var = XMVectorSubtract(XMVectorScale(V(m_wSq), 1.0f / m_wN), XMVectorMultiply(mean, mean));
        XMFLOAT3 vv; XMStoreFloat3(&vv, var);
        float vs = vv.x + vv.y + vv.z;
        if (!m_biasCalibrated) {
            XMFLOAT3 m; XMStoreFloat3(&m, mean);
            bool quiet = vs < kStillVarStart && XMVectorGetX(XMVector3Length(mean)) < 0.05f && (m_quietMeans.empty()
                || XMVectorGetX(XMVector3Length(XMVectorSubtract(mean, V(m_quietMeans.back())))) < kStillMeanStep);
            if (quiet) m_quietMeans.push_back(m); else m_quietMeans.clear();
            if (m_quietMeans.size() >= 8) {
                XMVECTOR sum = XMVectorZero();
                for (auto& q : m_quietMeans) sum = XMVectorAdd(sum, V(q));
                XMStoreFloat3(&m_bias, XMVectorScale(sum, 1.0f / m_quietMeans.size()));
                m_biasCalibrated = true; m_integ = {};
                SaveBias();
                LOGI("[head] гироскоп откалиброван по покою: %.5f %.5f %.5f", m_bias.x, m_bias.y, m_bias.z);
            }
        }
        m_lastStill = vs < kStillVarRun && XMVectorGetX(XMVector3Length(XMVectorSubtract(mean, V(m_bias)))) < 0.01f;
        if (m_lastStill) {
            XMStoreFloat3(&m_bias, XMVectorLerp(V(m_bias), mean, 0.05f));
            if (++m_saveCountdown >= 120) { m_saveCountdown = 0; SaveBias(); }   // ~30 с покоя — сохранить
        }
        m_wSum = m_wSq = {}; m_wN = 0;
    }

    XMVECTOR w = XMVectorSubtract(gyro, V(m_bias));
    XMStoreFloat3(&m_lastW, w);
    // Mahony: поправка наклона по гравитации, когда ускорение ≈ g.
    float an = XMVectorGetX(XMVector3Length(acc));
    XMVECTOR q = Q(m_q);
    if (an > 8.5f && an < 11.0f) {
        XMVECTOR aMeas = XMVectorScale(acc, 1.0f / an);
        XMVECTOR gPred = XMVector3Rotate(XMVectorSet(0, 1, 0, 0), XMQuaternionConjugate(q));   // «вверх» мира в осях датчика
        XMVECTOR e = XMVector3Cross(aMeas, gPred);
        XMVECTOR integ = XMVectorClamp(XMVectorAdd(V(m_integ), XMVectorScale(e, kKi * dt)),
                                       XMVectorReplicate(-kIntegMax), XMVectorReplicate(kIntegMax));
        XMStoreFloat3(&m_integ, integ);
        w = XMVectorAdd(w, XMVectorAdd(XMVectorScale(e, kKp), integ));
    }
    float angle = XMVectorGetX(XMVector3Length(w)) * dt;
    if (angle > 0) q = XMQuaternionNormalize(Mul(q, XMQuaternionRotationAxis(XMVector3Normalize(w), angle)));
    XMStoreFloat4(&m_q, q);
}

HeadPose HeadTracker::Pose(float predictSec) const {
    std::lock_guard lk(m_mx);
    HeadPose p;
    if (!m_init) return p;
    XMVECTOR q = Q(m_q);
    // Упреждение: доворот по последней угловой скорости (в осях датчика) на задержку вывода.
    XMVECTOR w = V(m_lastW);
    float wl = XMVectorGetX(XMVector3Length(w));
    if (predictSec > 0 && wl > 1e-4f) q = XMQuaternionNormalize(Mul(q, XMQuaternionRotationAxis(XMVectorScale(w, 1.0f / wl), wl * predictSec)));
    XMVECTOR refInv = XMQuaternionConjugate(Q(m_ref));
    XMStoreFloat4(&p.orient, Mul(refInv, q));
    p.valid = true;
    return p;
}
