package com.mysql.udf;

public interface LifeCycle {
    void init(Context context);

    void destroy();
}
