#pragma once
#include <cstdint>
// Format words and control values used by the original SzSkipOneFormat.
// Keep the native ANSI and Qt UTF-16 callers on the same color/toggle rules.
namespace classic_format {
inline bool space(unsigned c) {return c==' ' || c=='\t' || c=='\r' || c=='\n';}
template<class Char,class Next>
Char* wordStart(Char* p, Next next) {
    while (space(*p)) p=next(p);
    return p;
}
template<class Char,class Next>
Char* wordEnd(Char* p, Next next) {
    p=wordStart(p,next);
    while (*p && !space(*p)) p=next(p);
    return p;
}
inline constexpr int chCtlBold=0x02, chCtlColor=0x03, chCtlFixedPitchFont=0x11,
                     chCtlSymbol=0x12, chCtlItalic=0x16, chCtlUnderline=0x1f,
                     // Current IRC clients: italic is ^] and ^O ends all formatting.
                     // ^V (0x16) is still read as italic, as Classic Chat sent it.
                     chCtlItalicIrc=0x1d, chCtlReset=0x0f;
inline constexpr std::uint16_t wBold=0x0100,wItalic=0x0200,wUnderline=0x0400,
    wFixedPitch=0x0800,wSymbol=0x1000,wForeground=0x2000,wBackground=0x4000;
inline bool control(unsigned c) {
    return c==chCtlBold || c==chCtlColor || c==chCtlFixedPitchFont ||
           c==chCtlSymbol || c==chCtlItalic || c==chCtlUnderline ||
           c==chCtlItalicIrc || c==chCtlReset;
}
template<class Char>
inline const Char* skip(const Char* szInput, std::uint16_t* pwFormat)
{
	const Char *szRead = szInput;
	std::uint16_t wFormat{};


	if (pwFormat)
		wFormat = *pwFormat;

	switch (*szRead)
	{
		case chCtlColor:
		{
			// Maybe skip the colors too - format is ^c<color1>,<color2> where color1 and color2 are >=0 and <= 99
			// or ^c,<color> where color is >=0 and <= 99 
			// or ^c<color> where color is >=0 and <= 99
			if ('0' > *(szRead+1) || '9' < *(szRead+1))
			{
				if (*(szRead+1) == ',')
				{
					// ^c,?   case
					szRead++;
					if ('0' <= *(szRead+1) && '9' >= *(szRead+1))
					{
						// ^c,X? case
						// we already know that the foreground color is omitted and therefore takes the default value
						// also a background color is given
						if (pwFormat)
						{
							wFormat &= ~wForeground;
							wFormat |= wBackground;
							wFormat &= 0xFF00; // erase the old colors
						}
						szRead++;
						if ('0' <= *(szRead+1) && '9' >= *(szRead+1))
						{
							// ^c,XY case
							if (pwFormat)
								wFormat |= (((*szRead - '0') * 10 + (*(szRead+1) - '0')) % 16);
							szRead++;
						}
						else
						{
							// ^c,XR case
							if (pwFormat)
								wFormat |= (*szRead - '0');
						}
					}
					else
					{
						// ^c,R case: this is just a lonely ^c ==> back to default colors
						if (pwFormat)
						{
							wFormat &= ~wForeground;
							wFormat &= ~wBackground;
							wFormat &= 0xFF00;	// erase the old colors
						}
						szRead--;
					}
				}
				else
				{
					// this is just a lonely ^c ==> back to default colors
					if (pwFormat)
					{
						wFormat &= ~wForeground;
						wFormat &= ~wBackground;
						wFormat &= 0xFF00;	// erase the old colors
					}
				}
				break;
			}
			
			szRead++;
			// we already know that a foreground color is specified
			if (pwFormat)
			{
				wFormat |= wForeground;
				wFormat &= 0xFF0F;
			}
			if ('0' <= *(szRead+1) && '9' >= *(szRead+1))
			{
				// ^cWX case
				if (pwFormat)
					wFormat |= (((*szRead - '0') * 10 + (*(szRead+1) - '0')) % 16) << 4;
				szRead++;
				if (',' == *(szRead+1))
				{
					szRead++;
					if ('0' <= *(szRead+1) && '9' >= *(szRead+1))
					{
						// ^cWX,Y case
						if (pwFormat)
						{
							wFormat |= wBackground;
							wFormat &= 0xFFF0;
						}
						szRead++;
						if ('0' <= *(szRead+1) && '9' >= *(szRead+1))
						{
							// ^cWX,YZ case
							if (pwFormat)
								wFormat |= ((*szRead - '0') * 10 + (*(szRead+1) - '0')) % 16;
							szRead++;
						}
						else
						{
							// ^cWX,YR case
							if (pwFormat)
								wFormat |= (*szRead - '0');
						}
					}
					else
					{
						// ^cWX,R case
						szRead--;
					}
				}
			}
			else
			{
				if (',' == *(szRead+1))
				{
					// ^cW, case
					if (pwFormat)
						wFormat |= (*szRead - '0') << 4;
					szRead++;
					if ('0' <= *(szRead+1) && '9' >= *(szRead+1))
					{
						// ^cW,X case
						if (pwFormat)
						{
							wFormat |= wBackground;
							wFormat &= 0xFFF0;
						}

						szRead++;
						if ('0' <= *(szRead+1) && '9' >= *(szRead+1))
						{
							// ^cW,XY case
							if (pwFormat)
								wFormat |= ((*szRead - '0') * 10 + (*(szRead+1) - '0')) % 16;
							szRead++;
						}
						else
						{
							// ^cW,XR case
							if (pwFormat)
								wFormat |= (*szRead - '0');
						}
					}
					else
					{
						// ^cW,R case
						szRead--;
					}
				}
				else
				{
					// ^cWR case
					if (pwFormat)
						wFormat |= (*szRead - '0') << 4;
				}
			}
			break;
		}

		case chCtlBold:
			if (pwFormat)
			{
				if (wFormat & wBold)
					wFormat &= ~wBold;
				else
					wFormat |= wBold;
			}
			break;

		case chCtlReset:
			if (pwFormat)
				wFormat = 0;
			break;

		case chCtlItalicIrc:
		case chCtlItalic:
			if (pwFormat)
			{
				if (wFormat & wItalic)
					wFormat &= ~wItalic;
				else
					wFormat |= wItalic;
			}
			break;

		case chCtlFixedPitchFont:
			if (pwFormat)
			{
				if (wFormat & wFixedPitch)
					wFormat &= ~wFixedPitch;
				else
					wFormat |= wFixedPitch;
			}
			break;

		case chCtlUnderline:
			if (pwFormat)
			{
				if (wFormat & wUnderline)
					wFormat &= ~wUnderline;
				else
					wFormat |= wUnderline;
			}
			break;

		case chCtlSymbol:
			if (pwFormat)
			{
				if (wFormat & wSymbol)
					wFormat &= ~wSymbol;
				else
					wFormat |= wSymbol;
			}
			break;

		default:
			break;
	}

	if (pwFormat)
		*pwFormat = wFormat;

	return szRead + 1;
}


inline short writeChange(char* szFormatting, std::uint16_t wCurFormat, std::uint16_t wNextFormat, char chFirstFormattedChar)
{
	unsigned char byteForeground, byteBackground;
	short	cbReturn = 0;

	*szFormatting = '\0';

	if ((wNextFormat & wBold) != (wCurFormat & wBold))
		szFormatting[cbReturn++] = chCtlBold;
	if ((wNextFormat & wItalic) != (wCurFormat & wItalic))
		szFormatting[cbReturn++] = chCtlItalicIrc;
	if ((wNextFormat & wUnderline) != (wCurFormat & wUnderline))
		szFormatting[cbReturn++] = chCtlUnderline;
	if ((wNextFormat & wFixedPitch) != (wCurFormat & wFixedPitch))
		szFormatting[cbReturn++] = chCtlFixedPitchFont;
	if ((wNextFormat & wSymbol) != (wCurFormat & wSymbol))
		szFormatting[cbReturn++] = chCtlSymbol;
	if (((wNextFormat & wForeground) != (wCurFormat & wForeground)) ||
		((wNextFormat & 0x00F0) != (wCurFormat & 0x00F0)) ||	// has foreground color changed?
		((wNextFormat & 0x000F) != (wCurFormat & 0x000F)))		// has background color changed?
	{
		szFormatting[cbReturn++] = chCtlColor;
		if (wNextFormat & wForeground)
		{
			// Plain two-digit IRC colour numbers (00-15). Classic Chat added 16,
			// which current clients read as their extended colours.
			byteForeground = (wNextFormat >> 4) & 0x000F;
			szFormatting[cbReturn++] = '0' + (byteForeground/10);
			szFormatting[cbReturn++] = '0' + (byteForeground%10);
				if (((wNextFormat & wBackground) != (wCurFormat & wBackground)) ||
				((wNextFormat & 0x000F) != (wCurFormat & 0x000F)))
			{
				if (wNextFormat & wBackground)
				{
					szFormatting[cbReturn++] = ',';
					byteBackground = wNextFormat & 0x000F;
					szFormatting[cbReturn++] = '0' + (byteBackground/10);
					szFormatting[cbReturn++] = '0' + (byteBackground%10);
				}
			}
		}
		// else no more foreground formatting
		else
		{
			if (chFirstFormattedChar >= '0' && chFirstFormattedChar <= '9')
			{
				// hack to fix the ^k33 (for example) case (^k33 becomes ^k0133)
				// A bare ^C before a digit would read as a colour: separate them
				// with two bold toggles, which cancel out.
				szFormatting[cbReturn++] = chCtlBold;
				szFormatting[cbReturn++] = chCtlBold;
			}
		}
	}

	szFormatting[cbReturn] = '\0';
	return cbReturn;
}


}
