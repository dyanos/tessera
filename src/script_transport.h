#pragma once

#include <memory>
#include <string>

namespace tess_script {

class Transport {
    struct Impl;
    std::unique_ptr<Impl> impl;

public:
    Transport();
    ~Transport();
    bool start(const std::string& workerPath, int level, std::string& error);
    bool exchange(const std::string& request, std::string& response, std::string& error);
};

bool lockWorker(std::string& error);
int runWorker(int level);

}
