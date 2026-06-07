/*
Dynamic Time/Date Filter - implementation
Copyright (C) 2026 K_STYER1, GPLv2 or later
*/

#include <obs-module.h>
#include <plugin-support.h>
#include <util/bmem.h>
#include <util/dstr.h>

#include <string.h>
#include <time.h>

#include "iso-week.h"

struct dtd_filter {
	obs_source_t *self;

	bool parent_valid;
	obs_weak_source_t *parent;

	char *separator;

	bool show_time;
	bool show_uhr_text;
	bool show_seconds;
	bool show_date;
	bool show_weekday;
	bool show_calendar_week;

	double interval_s;
	double elapsed_s;

	char *last_text;
};

static bool parent_is_text_source(obs_source_t *parent)
{
	if (!parent)
		return false;
	const char *id = obs_source_get_unversioned_id(parent);
	if (!id)
		return false;
	return strcmp(id, "text_gdiplus") == 0 ||
	       strcmp(id, "text_gdiplus_v3") == 0 ||
	       strcmp(id, "text_ft2_source") == 0;
}

/* ISO 8601 week now lives in iso-week.h (shared with dock). */
#define dtd_iso_week iso_week_from_tm

static const char *weekday_key(int weekday)
{
	static const char *const keys[7] = {
		"WeekdaySunday", "WeekdayMonday", "WeekdayTuesday", "WeekdayWednesday",
		"WeekdayThursday", "WeekdayFriday", "WeekdaySaturday",
	};
	if (weekday < 0 || weekday > 6)
		weekday = 0;
	return keys[weekday];
}

static void dtd_compose_text(const struct dtd_filter *f, struct dstr *out)
{
	time_t raw = time(NULL);
	struct tm t;
#ifdef _WIN32
	localtime_s(&t, &raw);
#else
	localtime_r(&raw, &t);
#endif

	const char *sep = (f->separator && *f->separator) ? f->separator : " ";

	if (f->show_calendar_week) {
		dstr_catf(out, "%s %d", obs_module_text("CalendarWeekPrefix"), dtd_iso_week(&t));
	}

	if (f->show_weekday) {
		if (out->len)
			dstr_cat(out, sep);
		dstr_cat(out, obs_module_text(weekday_key(t.tm_wday)));
	}

	if (f->show_date) {
		if (out->len)
			dstr_cat(out, sep);
		char date_buf[64];
		const char *date_format = obs_module_text("DateFormat");
		if (!date_format || !*date_format || strcmp(date_format, "DateFormat") == 0)
			date_format = "%d.%m.%Y";
		if (strftime(date_buf, sizeof(date_buf), date_format, &t) == 0)
			date_buf[0] = '\0';
		dstr_cat(out, date_buf);
	}

	if (f->show_time) {
		if (out->len)
			dstr_cat(out, sep);
		if (f->show_seconds)
			dstr_catf(out, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
		else
			dstr_catf(out, "%02d:%02d", t.tm_hour, t.tm_min);
		if (f->show_uhr_text) {
			const char *suffix = obs_module_text("TimeSuffix");
			if (suffix && strcmp(suffix, "TimeSuffix") != 0)
				dstr_cat(out, suffix);
		}
	}
}

static const char *dtd_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("FilterName");
}

static void dtd_update(void *data, obs_data_t *settings)
{
	struct dtd_filter *f = data;

	int interval = (int)obs_data_get_int(settings, "update_interval");
	if (interval < 1)
		interval = 1;
	if (interval > 3600)
		interval = 3600;
	f->interval_s = (double)interval;

	const char *sep = obs_data_get_string(settings, "separator");
	bfree(f->separator);
	f->separator = bstrdup(sep && *sep ? sep : " ");

	f->show_time = obs_data_get_bool(settings, "show_time");
	f->show_uhr_text = obs_data_get_bool(settings, "show_uhr_text");
	f->show_seconds = obs_data_get_bool(settings, "show_seconds");
	f->show_date = obs_data_get_bool(settings, "show_date");
	f->show_weekday = obs_data_get_bool(settings, "show_weekday");
	f->show_calendar_week = obs_data_get_bool(settings, "show_calendar_week");

	if (!f->show_time && !f->show_date && !f->show_weekday && !f->show_calendar_week) {
		f->show_time = true;
		obs_data_set_bool(settings, "show_time", true);
	}

	bfree(f->last_text);
	f->last_text = NULL;
	f->elapsed_s = 1e9;
}

static void *dtd_create(obs_data_t *settings, obs_source_t *source)
{
	struct dtd_filter *f = bzalloc(sizeof(struct dtd_filter));
	f->self = source;
	f->separator = bstrdup(", ");
	f->interval_s = 20.0;
	f->elapsed_s = 1e9;
	dtd_update(f, settings);
	return f;
}

static void dtd_destroy(void *data)
{
	struct dtd_filter *f = data;
	if (!f)
		return;
	if (f->parent)
		obs_weak_source_release(f->parent);
	bfree(f->separator);
	bfree(f->last_text);
	bfree(f);
}

static void dtd_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "update_interval", 20);
	obs_data_set_default_string(settings, "separator", ", ");
	obs_data_set_default_bool(settings, "show_time", true);
	obs_data_set_default_bool(settings, "show_uhr_text", true);
	obs_data_set_default_bool(settings, "show_seconds", false);
	obs_data_set_default_bool(settings, "show_date", false);
	obs_data_set_default_bool(settings, "show_weekday", false);
	obs_data_set_default_bool(settings, "show_calendar_week", false);
}

static bool dtd_time_options_modified(obs_properties_t *props, obs_property_t *prop, obs_data_t *settings)
{
	UNUSED_PARAMETER(prop);
	bool show_time = obs_data_get_bool(settings, "show_time");
	bool show_seconds = obs_data_get_bool(settings, "show_seconds");
	obs_property_set_enabled(obs_properties_get(props, "show_seconds"), show_time);
	obs_property_set_enabled(obs_properties_get(props, "show_uhr_text"), show_time);
	obs_property_set_enabled(obs_properties_get(props, "update_interval"), !show_time || !show_seconds);
	return true;
}

static void dtd_filter_add(void *data, obs_source_t *parent)
{
	struct dtd_filter *f = data;
	if (f->parent)
		obs_weak_source_release(f->parent);
	f->parent = obs_source_get_weak_source(parent);
	f->parent_valid = parent_is_text_source(parent);
}

static void dtd_filter_remove(void *data, obs_source_t *parent)
{
	UNUSED_PARAMETER(parent);
	struct dtd_filter *f = data;
	f->parent_valid = false;
	if (f->parent) {
		obs_weak_source_release(f->parent);
		f->parent = NULL;
	}
}

static obs_properties_t *dtd_properties(void *data)
{
	struct dtd_filter *f = data;
	obs_properties_t *props = obs_properties_create();

	if (!f || !f->parent_valid) {
		obs_property_t *warn = obs_properties_add_text(props,
			"warning", obs_module_text("WarningTitle"),
			OBS_TEXT_INFO);
		obs_property_text_set_info_type(warn, OBS_TEXT_INFO_WARNING);
		obs_properties_add_text(props,
			"warning_help", obs_module_text("WarningHelp"),
			OBS_TEXT_INFO);
		return props;
	}

	obs_property_t *interval = obs_properties_add_int(props, "update_interval", obs_module_text("UpdateInterval"), 1, 3600, 1);
	obs_properties_add_text(props, "separator", obs_module_text("Separator"), OBS_TEXT_DEFAULT);
	obs_properties_add_bool(props, "show_calendar_week", obs_module_text("ShowCalendarWeek"));
	obs_properties_add_bool(props, "show_weekday", obs_module_text("ShowWeekday"));
	obs_properties_add_bool(props, "show_date", obs_module_text("ShowDate"));
	obs_property_t *show_time = obs_properties_add_bool(props, "show_time", obs_module_text("ShowTime"));
	obs_property_t *show_seconds = obs_properties_add_bool(props, "show_seconds", obs_module_text("ShowSeconds"));
	obs_properties_add_bool(props, "show_uhr_text", obs_module_text("ShowUhrText"));
	obs_property_set_modified_callback(show_time, dtd_time_options_modified);
	obs_property_set_modified_callback(show_seconds, dtd_time_options_modified);
	obs_property_set_enabled(obs_properties_get(props, "show_seconds"), f->show_time);
	obs_property_set_enabled(obs_properties_get(props, "show_uhr_text"), f->show_time);
	obs_property_set_enabled(interval, !f->show_time || !f->show_seconds);

	return props;
}

static void dtd_video_tick(void *data, float seconds)
{
	struct dtd_filter *f = data;
	f->elapsed_s += (double)seconds;

	double interval = (f->show_time && f->show_seconds) ? 1.0 : f->interval_s;
	if (f->elapsed_s < interval)
		return;
	f->elapsed_s = 0.0;

	if (!f->parent_valid)
		return;

	obs_source_t *parent = f->parent ? obs_weak_source_get_source(f->parent) : NULL;
	if (!parent)
		return;

	struct dstr text;
	dstr_init(&text);
	dtd_compose_text(f, &text);
	const char *buf = text.array ? text.array : "";

	if (f->last_text && strcmp(buf, f->last_text) == 0) {
		dstr_free(&text);
		obs_source_release(parent);
		return;
	}
	bfree(f->last_text);
	f->last_text = bstrdup(buf);

	obs_data_t *settings = obs_data_create();
	obs_data_set_string(settings, "text", buf);
	obs_source_update(parent, settings);
	obs_data_release(settings);
	dstr_free(&text);
	obs_source_release(parent);
}

static void dtd_video_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(effect);
	struct dtd_filter *f = data;
	obs_source_skip_video_filter(f->self);
}

struct obs_source_info dtd_filter_info = {
	.id = "dynamic_time_date_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW,
	.get_name = dtd_get_name,
	.create = dtd_create,
	.destroy = dtd_destroy,
	.update = dtd_update,
	.get_defaults = dtd_defaults,
	.get_properties = dtd_properties,
	.filter_add     = dtd_filter_add,
	.filter_remove  = dtd_filter_remove,
	.video_tick = dtd_video_tick,
	.video_render = dtd_video_render,
};
