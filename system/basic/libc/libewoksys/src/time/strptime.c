#include <time.h>
#include <string.h>
#include <stddef.h>

/*
 * Minimal strptime supporting the directives commonly used by media and
 * network code: date/time numbers, abbreviated/full month and weekday
 * names, and the composite %T/%R/%D/%F forms.
 */

static const char *month_names[] = {
	"January", "February", "March", "April", "May", "June",
	"July", "August", "September", "October", "November", "December"
};

static const char *wday_names[] = {
	"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
	"Saturday"
};

static int is_space_c(char c) {
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
		c == '\v' || c == '\f';
}

static const char *parse_num(const char *s, int min_digits, int max_digits,
		int *out) {
	int value = 0;
	int digits = 0;

	while (*s >= '0' && *s <= '9' && digits < max_digits) {
		value = value * 10 + (*s - '0');
		s++;
		digits++;
	}
	if (digits < min_digits)
		return NULL;
	*out = value;
	return s;
}

static const char *parse_name(const char *s, const char *names[], int count,
		int *out) {
	for (int i = 0; i < count; i++) {
		const char *n = names[i];
		const char *p = s;
		const char *q = n;
		int matched = 0;

		/* Match full name or 3-letter abbreviation, case-insensitive. */
		while (*p != '\0' && *q != '\0') {
			char a = *p;
			char b = *q;
			if (a >= 'A' && a <= 'Z')
				a += 'a' - 'A';
			if (b >= 'A' && b <= 'Z')
				b += 'a' - 'A';
			if (a != b)
				break;
			p++;
			q++;
			matched++;
		}
		if (matched >= 3 && (*q == '\0' || matched == (int)strlen(n) ||
					matched == 3)) {
			*out = i;
			return p;
		}
	}
	return NULL;
}

char *strptime(const char *s, const char *format, struct tm *tm) {
	/* Track whether a full calendar date (Y/y + m + d) or a day-of-year (%j)
	 * was supplied, so derived fields (tm_wday/tm_yday, and for %j tm_mon/
	 * tm_mday) can be filled in at the end like glibc does — a strptime()
	 * result must survive strptime -> mktime and direct tm_wday/tm_yday reads. */
	int have_year = 0, have_mon = 0, have_mday = 0, have_yday = 0;

	if (s == NULL || format == NULL || tm == NULL)
		return NULL;

	while (*format != '\0') {
		if (*format != '%') {
			if (is_space_c(*format)) {
				while (is_space_c(*s))
					s++;
				format++;
				continue;
			}
			if (*s != *format)
				return NULL;
			s++;
			format++;
			continue;
		}

		format++; /* skip '%' */
		switch (*format) {
		case 'Y': {
			int v;
			s = parse_num(s, 2, 4, &v);
			if (s == NULL)
				return NULL;
			tm->tm_year = v - 1900;
			have_year = 1;
			break;
		}
		case 'y': {
			int v;
			s = parse_num(s, 1, 2, &v);
			if (s == NULL)
				return NULL;
			tm->tm_year = (v >= 69) ? v : v + 100;
			have_year = 1;
			break;
		}
		case 'm': {
			int v;
			s = parse_num(s, 1, 2, &v);
			if (s == NULL || v < 1 || v > 12)
				return NULL;
			tm->tm_mon = v - 1;
			have_mon = 1;
			break;
		}
		case 'd':
		case 'e': {
			int v;
			while (*s == ' ')
				s++;
			s = parse_num(s, 1, 2, &v);
			if (s == NULL || v < 1 || v > 31)
				return NULL;
			tm->tm_mday = v;
			have_mday = 1;
			break;
		}
		case 'H': {
			int v;
			s = parse_num(s, 1, 2, &v);
			if (s == NULL || v > 23)
				return NULL;
			tm->tm_hour = v;
			break;
		}
		case 'I': {
			int v;
			s = parse_num(s, 1, 2, &v);
			if (s == NULL || v < 1 || v > 12)
				return NULL;
			tm->tm_hour = (v == 12) ? 0 : v;
			break;
		}
		case 'M': {
			int v;
			s = parse_num(s, 1, 2, &v);
			if (s == NULL || v > 59)
				return NULL;
			tm->tm_min = v;
			break;
		}
		case 'S': {
			int v;
			s = parse_num(s, 1, 2, &v);
			if (s == NULL || v > 60)
				return NULL;
			tm->tm_sec = v;
			break;
		}
		case 'j': {
			int v;
			s = parse_num(s, 1, 3, &v);
			if (s == NULL || v < 1 || v > 366)
				return NULL;
			tm->tm_yday = v - 1;
			have_yday = 1;
			break;
		}
		case 'b':
		case 'h':
		case 'B': {
			int v;
			s = parse_name(s, month_names, 12, &v);
			if (s == NULL)
				return NULL;
			tm->tm_mon = v;
			have_mon = 1;
			break;
		}
		case 'a':
		case 'A': {
			int v;
			s = parse_name(s, wday_names, 7, &v);
			if (s == NULL)
				return NULL;
			tm->tm_wday = v;
			break;
		}
		case 'p': {
			if ((*s == 'A' || *s == 'a') &&
					(s[1] == 'M' || s[1] == 'm')) {
				if (tm->tm_hour == 12)
					tm->tm_hour = 0;
				s += 2;
			} else if ((*s == 'P' || *s == 'p') &&
					(s[1] == 'M' || s[1] == 'm')) {
				if (tm->tm_hour >= 1 && tm->tm_hour <= 11)
					tm->tm_hour += 12;
				s += 2;
			} else {
				return NULL;
			}
			break;
		}
		case 'T': {
			char *r = strptime(s, "%H:%M:%S", tm);
			if (r == NULL)
				return NULL;
			s = r;
			break;
		}
		case 'R': {
			char *r = strptime(s, "%H:%M", tm);
			if (r == NULL)
				return NULL;
			s = r;
			break;
		}
		case 'D': {
			char *r = strptime(s, "%m/%d/%y", tm);
			if (r == NULL)
				return NULL;
			s = r;
			break;
		}
		case 'F': {
			char *r = strptime(s, "%Y-%m-%d", tm);
			if (r == NULL)
				return NULL;
			s = r;
			break;
		}
		case 'n':
		case 't':
			while (is_space_c(*s))
				s++;
			break;
		case '%':
			if (*s != '%')
				return NULL;
			s++;
			break;
		case '\0':
			return NULL;
		default:
			/* Unknown directive: try to match it literally. */
			if (*s != *format)
				return NULL;
			s++;
			break;
		}
		format++;
	}

	/* Fill derived tm_wday/tm_yday (and mon/mday for %j) like glibc, using the
	 * struct's defaults for whatever was not parsed. A time-only or bare-%j
	 * format fills nothing. */
	if (have_mon || have_mday || (have_yday && have_year)) {
		struct tm calc = *tm;
		if (have_yday && !have_mday) {
			/* Derive tm_mon/tm_mday from day-of-year: mktime-style
			 * normalisation expects mday, so start from Jan 1 + yday. */
			calc.tm_mon = 0;
			calc.tm_mday = 1 + tm->tm_yday;
		}
		calc.tm_isdst = 0;
		/* timegm() interprets the fields as UTC and normalises them,
		 * filling tm_wday/tm_yday/tm_mon/tm_mday consistently. */
		(void)timegm(&calc);
		tm->tm_wday = calc.tm_wday;
		tm->tm_yday = calc.tm_yday;
		if (have_yday && !have_mday) {
			tm->tm_mon = calc.tm_mon;
			tm->tm_mday = calc.tm_mday;
		}
	}
	else if (have_year) {
		/* Bare year, no month/day: glibc leaves tm_yday = -1; mktime re-derives it. */
		tm->tm_yday = -1;
	}

	return (char *)s;
}
