disable_query_log;
--require r/true.require
select plugin_status = 'Active' as `TRUE` from information_schema.plugins where plugin_name = 'Java' and plugin_type = 'PSM LANGUAGE';
enable_query_log;
