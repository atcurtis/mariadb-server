#
# Check if server has support for loading udf's
# i.e it will support dlopen
#
--require r/have_dynamic_loading.require
disable_query_log;
show variables like "have_dynamic_loading";
enable_query_log;

#
# Check if the variable PSMEXAMPLE_PLUGIN is set
#
--require r/have_psmexample_plugin.require
disable_query_log;
eval select LENGTH("$PSMEXAMPLE_PLUGIN") > 0 as "have_psmexample_plugin";
enable_query_log;
