#pragma once

class PreyFilesPatchTask
{
public:
    std::function<void(std::string_view msg)> logCallback;
    std::function<void(std::string_view msg, float progress)> progressCallback;

    explicit PreyFilesPatchTask(bool mooncrash = false);

    static bool IsPatchingRequired(bool mooncrash = false);
    void RunTask();

private:
    bool m_Mooncrash = false;
};
