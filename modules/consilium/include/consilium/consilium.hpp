#pragma once
#ifndef CONSILIUM_HAS_INTENTIO
#define CONSILIUM_HAS_INTENTIO 1
#endif
#ifndef CONSILIUM_HAS_VOLUNTAS
#define CONSILIUM_HAS_VOLUNTAS 1
#endif
#ifndef CONSILIUM_HAS_COORDINATOR
#define CONSILIUM_HAS_COORDINATOR 1
#endif
#if CONSILIUM_HAS_INTENTIO
#include "consilium/intentio.hpp"
#endif
#if CONSILIUM_HAS_VOLUNTAS
#include "consilium/voluntas.hpp"
#endif
#if CONSILIUM_HAS_COORDINATOR
#include "consilium/coordinator/consilium_coordinator.hpp"
#endif
