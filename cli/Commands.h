#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>
using Args = std::vector<std::string>;
struct Command { std::string help; std::function<int(const Args&)> run; };
std::map<std::string, Command>& commands();
/// Define one at namespace scope in cmd_*.cpp to register a command.
struct Register { Register(std::string name, Command c) { commands()[std::move(name)] = std::move(c); } };
