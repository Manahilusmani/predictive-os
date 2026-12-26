#pragma once
#include <string>

// Dashboard ko data dene ke liye (forecaster / policy module call karein).

// Forecaster ki predicted AVAILABLE memory, MB mein.
void dashboard_set_predicted_mem(double predictedAvailMB);

// Action log mein aik line add karo, e.g. "reniced firefox to 10".
void dashboard_log_action(const std::string& text);
