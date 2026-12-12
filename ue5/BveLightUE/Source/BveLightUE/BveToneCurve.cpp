#include "BveToneCurve.h"

#include "Misc/EngineVersionComparison.h"

#include <cmath>

// A filmic tone curve for the post-process settings Slope, Toe, Shoulder, BlackClip, WhiteClip and the blend
// ToneCurveAmount, so that the application can predict what a colour will look like on screen. Another engine
// version may show another curve: then check that this one still gives the same picture (-BlFogTest= with
// -BlToneCal) and change this line.
static_assert(ENGINE_MAJOR_VERSION == 5 && ENGINE_MINOR_VERSION == 8,
	"BveToneCurve.cpp predicts the engine's filmic tone curve: check it against this engine version first");

namespace BveTone
{
	// A log encoding of 14 stops, mid grey 0.18 at 444 of 1023: where the samples of the table lie.
	static double LogToLin(double V)
	{
		return FMath::Pow(2.0, (V - 444.0 / 1023.0) * 14.0) * 0.18;
	}

	// sRGB transfer function (IEC 61966-2-1)
	double SrgbEncode(double Linear)
	{
		return Linear < 0.00313067 ? Linear * 12.92 : 1.055 * FMath::Pow(Linear, 1.0 / 2.4) - 0.055;
	}

	double SrgbDecode(double Display)
	{
		return Display > 0.04045 ? FMath::Pow((Display + 0.055) / 1.055, 2.4) : Display / 12.92;
	}

	// The curve for one channel, before it is clamped at 0. X > 0.
	// In L = log10(X) it is a straight line of gradient Slope, with a toe below and a shoulder above. Toe and
	// shoulder are tanh curves that meet the line with its value and gradient; their heights come from the clips:
	//   toe(L)      = Ts * (1 + tanh(Slope / Ts * (L - Lt))) - BlackClip,   Ts = 1 + BlackClip - Toe
	//   shoulder(L) = (1 + WhiteClip) - Ss * (1 - tanh(Slope / Ss * (L - Ls))),   Ss = 1 + WhiteClip - Shoulder
	//   line(L)     = Slope * (L - Lt) + (1 - Toe)
	// The line leaves the toe at height 1 - Toe (L = Lt) and enters the shoulder at height Shoulder (L = Ls). Lt
	// is placed so that mid grey stays mid grey (0.18 in, 0.18 out): on the line when the toe is short (Toe > 0.8),
	// else on the toe. Between Lt and Ls the two halves are blended by a smoothstep.
	static double FilmChannel(const FFilm& F, double X)
	{
		const double Ts = 1.0 + F.BlackClip - F.Toe;
		const double Ss = 1.0 + F.WhiteClip - F.Shoulder;
		const double Grey = 0.18, LogGrey = std::log10(Grey);
		const double Lt = F.Toe > 0.8
			? LogGrey + (1.0 - F.Toe - Grey) / F.Slope
			: LogGrey - std::atanh((Grey + F.BlackClip) / Ts - 1.0) * Ts / F.Slope;
		const double Ls = Lt + (F.Shoulder + F.Toe - 1.0) / F.Slope;

		const double L = std::log10(X);
		const double Line = F.Slope * (L - Lt) + (1.0 - F.Toe);
		const double Lower = L < Lt ? Ts * (1.0 + std::tanh(F.Slope / Ts * (L - Lt))) - F.BlackClip : Line;
		const double Upper = L > Ls ? (1.0 + F.WhiteClip) - Ss * (1.0 - std::tanh(F.Slope / Ss * (L - Ls))) : Line;
		const double Width = FMath::Abs(Ls - Lt);
		// (toe and shoulder meeting in one point, Toe + Shoulder = 1: a step, the limit from either side)
		double T = Width < 1.0e-12 ? (L < Lt ? 0.0 : 1.0) : FMath::Clamp((L - FMath::Min(Lt, Ls)) / Width, 0.0, 1.0);
		T = T * T * (3.0 - 2.0 * T);
		return FMath::Lerp(Lower, Upper, T);
	}

	// where the engine's table ends: brighter values are shown as this one
	static double TableEnd()
	{
		return LogToLin(1.0) - LogToLin(0.0);
	}

	double Display(const FFilm& F, double X)
	{
		X = FMath::Min(X, TableEnd());
		// (x = 0: log10 is minus infinity, the toe's lower end; the curve is clamped at 0 before the blend)
		const double Film = X > 0.0 ? FMath::Max(FilmChannel(F, X), 0.0) : FMath::Max(-F.BlackClip, 0.0);
		const double Linear = FMath::Max(FMath::Lerp(FMath::Max(X, 0.0), Film, F.Amount), 0.0);
		return FMath::Min(SrgbEncode(Linear), 1.0);
	}

	bool Build(const FFilm& F, int32 LutSize, FTable& Out)
	{
		// settings the formula has no curve for (it divides by these)
		const double ToeScale = 1.0 + F.BlackClip - F.Toe, ShoulderScale = 1.0 + F.WhiteClip - F.Shoulder;
		const bool bFinite = FMath::IsFinite(F.Slope) && FMath::IsFinite(F.Toe) && FMath::IsFinite(F.Shoulder)
			&& FMath::IsFinite(F.BlackClip) && FMath::IsFinite(F.WhiteClip) && FMath::IsFinite(F.Amount);
		if (!bFinite || F.Slope < 1.0e-3 || ToeScale < 1.0e-3 || ShoulderScale < 1.0e-3 || F.Amount < 0.0 || F.Amount > 1.0
			|| F.BlackClip < 0.0 || F.WhiteClip < 0.0)
		{
			return false;
		}
		if (F.Toe <= 0.8)
		{
			const double Bt = (0.18 + F.BlackClip) / ToeScale - 1.0;  // the toe's placement takes atanh(Bt)
			if (Bt <= -1.0 + 1.0e-9 || Bt >= 1.0 - 1.0e-9)
			{
				return false;
			}
		}
		// From the first point of the engine's own table above black (below it the engine draws a straight line
		// to black, as the materials do below the first sample) to its end.
		const double First = LogToLin(1.0 / FMath::Max(LutSize - 1, 1)) - LogToLin(0.0);
		const double Lo = FMath::Log2(First), Hi = FMath::Log2(TableEnd());
		if (!(Hi > Lo + 1.0))
		{
			return false;
		}
		FTable T;
		double Prev = 0.0;
		for (int32 I = 0; I < Count; ++I)
		{
			const double D = Display(F, FMath::Pow(2.0, Lo + (Hi - Lo) * I / (Count - 1)));
			if (!FMath::IsFinite(D))
			{
				return false;
			}
			Prev = FMath::Max(Prev, D);  // (the curve never falls; this only keeps rounding from saying otherwise)
			T.Y[I] = (float)Prev;
		}
		T.Log0 = (float)Lo;
		T.InvStep = (float)((Count - 1) / (Hi - Lo));
		Out = T;
		return true;
	}

	float FTable::Forward(float X) const
	{
		const float X0 = FMath::Pow(2.f, Log0);
		if (!(X > X0))
		{
			return Y[0] * (FMath::Max(X, 0.f) / X0);
		}
		const float U = (FMath::Log2(X) - Log0) * InvStep;
		if (U >= (float)(Count - 1))
		{
			return Y[Count - 1];
		}
		const int32 I = FMath::Min((int32)U, Count - 2);
		return FMath::Lerp(Y[I], Y[I + 1], U - (float)I);
	}

	float FTable::Inverse(float Display) const
	{
		const float M = FMath::Clamp(Display, 0.f, Y[Count - 1]);
		const float X0 = FMath::Pow(2.f, Log0);
		if (!(M > Y[0]))
		{
			return Y[0] > 0.f ? X0 * (M / Y[0]) : 0.f;
		}
		int32 Lo = 0, Hi = Count - 1;  // Y[Lo] < M <= Y[Hi]: the first sample that reaches M ends up in Hi
		for (int32 K = 0; K < 6; ++K)
		{
			const int32 Mid = (Lo + Hi) >> 1;
			if (Y[Mid] < M)
			{
				Lo = Mid;
			}
			else
			{
				Hi = Mid;
			}
		}
		return FMath::Pow(2.f, Log0 + ((float)Lo + (M - Y[Lo]) / (Y[Hi] - Y[Lo])) / InvStep);
	}
}
