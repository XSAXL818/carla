#include "TestPlatformApi.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/PlatformTime.h"

#if PLATFORM_WINDOWS
// GetExtendedTcpTable: is anything still listening on the backend's port? (see
// RefreshBackendPortState). Same idiom as CarlaEngine.cpp -- IPHlpApi under the
// platform type guards plus an explicit #pragma, so Build.cs stays untouched.
THIRD_PARTY_INCLUDES_START
#include "Windows/WindowsHWrapper.h"
#include "Windows/AllowWindowsPlatformTypes.h"
#include <IPHlpApi.h>
#include "Windows/HideWindowsPlatformTypes.h"
THIRD_PARTY_INCLUDES_END
#pragma comment(lib, "iphlpapi.lib")
#endif // PLATFORM_WINDOWS

namespace
{
	double NumberField(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key, double Fallback = 0.0)
	{
		double Value = Fallback;
		if (Obj.IsValid())
		{
			Obj->TryGetNumberField(Key, Value);
		}
		return Value;
	}

	FString StringField(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key)
	{
		FString Value;
		if (Obj.IsValid())
		{
			Obj->TryGetStringField(Key, Value);
		}
		return Value;
	}

	const TArray<TSharedPtr<FJsonValue>>* ArrayField(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key)
	{
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		if (Obj.IsValid())
		{
			Obj->TryGetArrayField(Key, Array);
		}
		return Array;
	}

	TSharedPtr<FJsonObject> AsObject(const TSharedPtr<FJsonValue>& Value)
	{
		return (Value.IsValid() && Value->Type == EJson::Object) ? Value->AsObject() : nullptr;
	}

	/** True when the object carries this key at all (a schema may omit min/max). */
	bool HasField(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key)
	{
		return Obj.IsValid() && Obj->HasField(Key);
	}

	/**
	 * One row of the IPv6 table, laid out exactly like the SDK's
	 * MIB_TCP6ROW_OWNER_PID. Declared here because this file does not include
	 * winsock, and only dwLocalPort of it is read.
	 */
	struct FCarlaTcp6RowOwnerPid
	{
		UCHAR ucLocalAddr[16];
		DWORD dwLocalScopeId;
		DWORD dwLocalPort;
		UCHAR ucRemoteAddr[16];
		DWORD dwRemoteScopeId;
		DWORD dwRemotePort;
		DWORD dwState;
		DWORD dwOwningPid;
	};

	struct FCarlaTcp6TableOwnerPid
	{
		DWORD dwNumEntries;
		FCarlaTcp6RowOwnerPid table[1];
	};

	/**
	 * Whether any socket is *bound* to @a Port (a listener), read from the OS.
	 * Deliberately not a connect(): a listen socket answers this question
	 * without touching the backend, without waiting for a handshake and without
	 * leaving a connection behind, and it stays correct while the process is too
	 * busy to accept. @a bKnown is false where the query is unavailable, which
	 * leaves the /health answer as the only evidence there.
	 */
	bool IsPortListening(uint16 Port, bool& bKnown)
	{
		bKnown = false;

#if PLATFORM_WINDOWS
		// dwLocalPort carries the port in network byte order, in both tables.
		const auto NetworkPort = [](ULONG LocalPort) -> uint16
		{
			return static_cast<uint16>(((LocalPort & 0x00FFu) << 8u) | ((LocalPort & 0xFF00u) >> 8u));
		};
		// IPv4 and IPv6 are two tables (ulAf 2 and 23) with differently shaped
		// rows. Only the fields this needs are declared here, so the file does not
		// have to pull winsock in for AF_INET / MIB_TCP6TABLE_OWNER_PID.
		const auto FillTable = [](ULONG Family, TArray<uint8>& Rows) -> bool
		{
			DWORD Size = 0u;
			if (::GetExtendedTcpTable(nullptr, &Size, 0, Family, TCP_TABLE_OWNER_PID_LISTENER, 0)
				!= ERROR_INSUFFICIENT_BUFFER || Size == 0u)
			{
				return false;
			}
			Rows.SetNumUninitialized(static_cast<int32>(Size));
			return ::GetExtendedTcpTable(Rows.GetData(), &Size, 0, Family,
				TCP_TABLE_OWNER_PID_LISTENER, 0) == NO_ERROR;
		};
		TArray<uint8> V4Rows;
		TArray<uint8> V6Rows;
		bool bQueried = false;
		if (FillTable(2u /* AF_INET */, V4Rows))
		{
			bQueried = true;
			const auto *Table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID *>(V4Rows.GetData());
			for (DWORD Index = 0u; Index < Table->dwNumEntries; ++Index)
			{
				if (NetworkPort(Table->table[Index].dwLocalPort) == Port)
				{
					// A match is an answer too: the early return must not skip
					// bKnown, or a listener would read back as Unknown and the
					// panel would lose exactly the fact it probed for.
					bKnown = true;
					return true;
				}
			}
		}
		if (FillTable(23u /* AF_INET6 */, V6Rows))
		{
			bQueried = true;
			// A backend bound to ::1 does not appear in the IPv4 table.
			const auto *Table = reinterpret_cast<const FCarlaTcp6TableOwnerPid *>(V6Rows.GetData());
			for (DWORD Index = 0u; Index < Table->dwNumEntries; ++Index)
			{
				if (NetworkPort(Table->table[Index].dwLocalPort) == Port)
				{
					bKnown = true;
					return true;
				}
			}
		}
		// An empty table is an answer ("nothing is bound"), not a failure: only a
		// failed query leaves the question open.
		bKnown = bQueried;
		return false;
#else
		(void) Port;
		return false;
#endif // PLATFORM_WINDOWS
	}

	/** The port of an http://host:port base URL, or 0 when there is none. */
	int32 PortOfUrl(const FString& Url)
	{
		int32 Colon = INDEX_NONE;
		if (!Url.FindLastChar(TEXT(':'), Colon))
		{
			return 0;
		}
		const FString Digits = Url.Mid(Colon + 1);
		if (Digits.IsEmpty() || !Digits.IsNumeric())
		{
			return 0;
		}
		const int32 Port = FCString::Atoi(*Digits);
		return (Port > 0 && Port <= 65535) ? Port : 0;
	}

	/**
	 * Whether a base URL points at this machine. Only then does the local socket
	 * table say anything about the backend: a backend on another host has no
	 * listener here, so probing the same port locally would report a perfectly
	 * healthy remote backend as gone. Unknown is the honest answer there, and it
	 * leaves the /health answer as the only evidence, exactly as before.
	 */
	bool IsLoopbackUrl(const FString& Url)
	{
		// Single-argument Find(): the bool-and-index overloads of FString::Find
		// resolve differently for a TCHAR* subject and trip an assertion inside
		// FString::Find, so this stays with the plain index form.
		const int32 SchemeEnd = Url.Find(TEXT("://"));
		if (SchemeEnd == INDEX_NONE)
		{
			return false;
		}
		const FString Rest = Url.Mid(SchemeEnd + 3);
		const int32 PathStart = Rest.Find(TEXT("/"));
		const FString Authority = (PathStart == INDEX_NONE) ? Rest : Rest.Left(PathStart);

		FString Host = Authority;
		int32 PortColon = INDEX_NONE;
		if (Authority.FindLastChar(TEXT(':'), PortColon))
		{
			// A bracketed IPv6 literal keeps its own colons inside the brackets;
			// only a colon after the closing bracket is the port separator.
			const int32 Bracket = Authority.Find(TEXT("]"));
			if (Bracket == INDEX_NONE || PortColon > Bracket)
			{
				Host = Authority.Left(PortColon);
			}
		}
		Host.TrimStartAndEndInline();
		Host.RemoveFromStart(TEXT("["));
		Host.RemoveFromEnd(TEXT("]"));

		return Host.Equals(TEXT("localhost"), ESearchCase::IgnoreCase)
			|| Host.Equals(TEXT("::1"), ESearchCase::IgnoreCase)
			|| Host.StartsWith(TEXT("127."));
	}

	/** One number as JSON, without the trailing zeros Printf's %f would add. */
	FString JsonNumber(float Value)
	{
		FString Out = FString::Printf(TEXT("%g"), Value);
		if (Out == TEXT("-0"))
		{
			Out = TEXT("0");
		}
		return Out;
	}

	/** A JSON string literal, quotes and backslashes escaped. */
	FString JsonString(const FString& Value)
	{
		FString Out = Value;
		Out.ReplaceInline(TEXT("\\"), TEXT("\\\\"));
		Out.ReplaceInline(TEXT("\""), TEXT("\\\""));
		return FString::Printf(TEXT("\"%s\""), *Out);
	}

	/** An object field, or null when it is absent / not an object. */
	TSharedPtr<FJsonObject> ObjectField(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Key)
	{
		const TSharedPtr<FJsonObject>* Found = nullptr;
		if (Obj.IsValid() && Obj->TryGetObjectField(Key, Found) && Found && Found->IsValid())
		{
			return *Found;
		}
		return nullptr;
	}

	/**
	 * The custom weather block's body: `{"cloudiness":60,...}`, straight from the
	 * panel's knob map. Used by both the session config and the live
	 * /sessions/{id}/weather call, so the two can never disagree about the
	 * payload shape.
	 */
	FString CustomWeatherJson(const TMap<FString, float>& Custom)
	{
		FString Out = TEXT("{");
		bool bFirst = true;
		for (const TPair<FString, float>& Pair : Custom)
		{
			Out += FString::Printf(TEXT("%s%s:%s"), bFirst ? TEXT("") : TEXT(","),
				*JsonString(Pair.Key), *JsonNumber(Pair.Value));
			bFirst = false;
		}
		Out += TEXT("}");
		return Out;
	}
}

// ---------------------------------------------------------------------- //
// algorithm parameters: the schema is the only source of truth
// ---------------------------------------------------------------------- //
FAlgoParamValue DefaultAlgoParamValue(const FAlgoParam& Param)
{
	FAlgoParamValue Value;
	Value.Type = Param.Type;
	if (Param.Type == TEXT("number"))
	{
		Value.Number = Param.NumberDefault;
	}
	else if (Param.Type == TEXT("bool"))
	{
		Value.bBool = Param.bBoolDefault;
	}
	else
	{
		// enum and every string-shaped type: the schema's own default, verbatim.
		Value.StringValue = Param.StringDefault;
		if (Param.Type == TEXT("enum") && Value.StringValue.IsEmpty() && Param.Options.Num() > 0)
		{
			// A schema that declares an enum without a default still has to render
			// as something selected; the first option is the only defensible pick.
			Value.StringValue = Param.Options[0].Value;
		}
	}
	return Value;
}

FAlgoParamValue ResolveAlgoParamValue(const FAlgoParam& Param,
	const TMap<FString, FAlgoParamValue>& Values)
{
	if (const FAlgoParamValue* Found = Values.Find(Param.Key))
	{
		if (Found->bUserSet && Found->Type == Param.Type)
		{
			return *Found;
		}
	}
	return DefaultAlgoParamValue(Param);
}

FString AlgoParamLabel(const FAlgoParam& Param)
{
	if (!Param.Label.IsEmpty())
	{
		return Param.Label;
	}
	// No label in the schema: turn the key into something readable instead of
	// printing "target_speed_kmh" at the user.
	FString Out;
	Out.Reserve(Param.Key.Len());
	bool bUpperNext = true;
	for (const TCHAR Ch : Param.Key)
	{
		if (Ch == TEXT('_') || Ch == TEXT('-') || Ch == TEXT('.'))
		{
			bUpperNext = true;
			Out.AppendChar(TEXT(' '));
			continue;
		}
		Out.AppendChar(bUpperNext ? FChar::ToUpper(Ch) : Ch);
		bUpperNext = false;
	}
	Out.TrimStartAndEndInline();
	return Out.IsEmpty() ? Param.Key : Out;
}

FString FTestPlatformApi::RootUrl()
{
	FString Override;
	if (!FParse::Value(FCommandLine::Get(), TEXT("TestPlatformBackend="), Override))
	{
		return TEXT("http://127.0.0.1:8765");
	}

	// Every HTTP caller appends "/..." to this base, so a trailing slash would
	// produce "//sessions/current" (a 404), and a hand-typed host:port carries
	// no scheme at all. Normalise here, the one place the URL is resolved.
	Override.TrimStartAndEndInline();
	if (!Override.Contains(TEXT("://")))
	{
		Override = FString(TEXT("http://")) + Override;
	}
	while (Override.EndsWith(TEXT("/")))
	{
		Override.LeftChopInline(1);
	}
	if (Override.IsEmpty() || Override.EndsWith(TEXT(":")))
	{
		// Nothing usable was supplied (e.g. "http://"); keep the default base.
		return TEXT("http://127.0.0.1:8765");
	}
	return Override;
}

// ---------------------------------------------------------------------- //
// HTTP plumbing
// ---------------------------------------------------------------------- //
void FTestPlatformApi::GetJson(
	const FString& Path, TFunction<void(bool, const TSharedPtr<FJsonObject>&)> Done)
{
	const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(RootUrl() + Path);
	Request->SetVerb(TEXT("GET"));
	Request->SetTimeout(12.f);
	Request->OnProcessRequestComplete().BindLambda(
		[Done](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
		{
			TSharedPtr<FJsonObject> Root;
			const bool bHttpOk = bOk && Response.IsValid() &&
				Response->GetResponseCode() >= 200 && Response->GetResponseCode() < 300;
			if (bHttpOk)
			{
				const TSharedRef<TJsonReader<>> Reader =
					TJsonReaderFactory<>::Create(Response->GetContentAsString());
				FJsonSerializer::Deserialize(Reader, Root);
			}
			if (Done)
			{
				Done(bHttpOk && Root.IsValid(), Root);
			}
		});
	Request->ProcessRequest();
}

void FTestPlatformApi::PostJson(
	const FString& Path, const FString& Body,
	TFunction<void(bool, const TSharedPtr<FJsonObject>&, const FString&)> Done)
{
	const FString Endpoint = RootUrl();
	const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(Endpoint + Path);
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetContentAsString(Body);
	Request->SetTimeout(180.f); // preview may load a whole map
	Request->OnProcessRequestComplete().BindLambda(
		[Done, Endpoint](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
		{
			TSharedPtr<FJsonObject> Root;
			FString Error;
			bool bHttpOk = bOk && Response.IsValid();
			if (bHttpOk)
			{
				const int32 Code = Response->GetResponseCode();
				bHttpOk = Code >= 200 && Code < 300;
				const TSharedRef<TJsonReader<>> Reader =
					TJsonReaderFactory<>::Create(Response->GetContentAsString());
				FJsonSerializer::Deserialize(Reader, Root);
				if (!bHttpOk && Root.IsValid())
				{
					Error = StringField(Root, TEXT("detail"));
				}
				if (!bHttpOk && Error.IsEmpty() && Response->GetResponseCode() != 0)
				{
					Error = FString::Printf(TEXT("HTTP %d"), Code);
				}
			}
			else
			{
				Error = FString::Printf(TEXT("后端无响应（%s）"), *Endpoint);
			}
			if (Done)
			{
				Done(bHttpOk, Root, Error);
			}
		});
	Request->ProcessRequest();
}

// ---------------------------------------------------------------------- //
// catalog
// ---------------------------------------------------------------------- //
void FTestPlatformApi::LoadCatalog()
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	// One completion per endpoint below. The panel retries the catalog while the
	// backend answers but is not ready yet; without this counter a retry could
	// issue another five requests before the previous five returned.
	PendingCatalogRequests += 5;
	auto CatalogReply = [Weak]() -> TSharedPtr<FTestPlatformApi>
	{
		TSharedPtr<FTestPlatformApi> This = Weak.Pin();
		if (This.IsValid())
		{
			This->PendingCatalogRequests = FMath::Max(0, This->PendingCatalogRequests - 1);
		}
		return This;
	};

	GetJson(TEXT("/maps"), [Weak, CatalogReply](bool bOk, const TSharedPtr<FJsonObject>& Root)
	{
		TSharedPtr<FTestPlatformApi> This = CatalogReply();
		if (!This.IsValid())
		{
			return;
		}
		This->MapsCache.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* Maps = ArrayField(Root, TEXT("maps")))
		{
			for (const TSharedPtr<FJsonValue>& Entry : *Maps)
			{
				const TSharedPtr<FJsonObject> Obj = AsObject(Entry);
				if (!Obj.IsValid())
				{
					continue;
				}
				FMapInfo Info;
				Info.Id = StringField(Obj, TEXT("id"));
				Info.Name = StringField(Obj, TEXT("name"));
				if (Info.Name.IsEmpty())
				{
					Info.Name = Info.Id;
				}
				Info.Roads = static_cast<int32>(NumberField(Obj, TEXT("roads")));
				Info.Junctions = static_cast<int32>(NumberField(Obj, TEXT("junctions")));
				if (const TArray<TSharedPtr<FJsonValue>>* Presets = ArrayField(Obj, TEXT("presets")))
				{
					for (const TSharedPtr<FJsonValue>& PresetValue : *Presets)
					{
						const TSharedPtr<FJsonObject> PresetObj = AsObject(PresetValue);
						if (!PresetObj.IsValid())
						{
							continue;
						}
						FMapPreset Preset;
						Preset.Id = StringField(PresetObj, TEXT("id"));
						Preset.Name = StringField(PresetObj, TEXT("name"));
						Preset.Kind = StringField(PresetObj, TEXT("kind"));
						Preset.LengthKm = static_cast<float>(NumberField(PresetObj, TEXT("length_km")));
						Preset.Waypoints = static_cast<int32>(NumberField(PresetObj, TEXT("waypoints")));
						Info.Presets.Add(Preset);
					}
				}
				This->MapsCache.Add(Info);
				This->PresetsByMap.Add(Info.Id, Info.Presets);
			}
		}
		This->LastError = bOk ? FString() : TEXT("读取地图列表失败");
		if (bOk)
		{
			// A catalog answer is backend liveness evidence too: /health may not
			// have completed yet when the panel opens against a running backend.
			This->bBackendResponding = true;
			This->bBackendAnswerKnown = true;
		}
		This->bReady = This->MapsCache.Num() > 0;
	});

	GetJson(TEXT("/vehicles"), [Weak, CatalogReply](bool bOk, const TSharedPtr<FJsonObject>& Root)
	{
		TSharedPtr<FTestPlatformApi> This = CatalogReply();
		if (!This.IsValid())
		{
			return;
		}
		This->VehiclesCache.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* Items = ArrayField(Root, TEXT("vehicles")))
		{
			for (const TSharedPtr<FJsonValue>& Entry : *Items)
			{
				const TSharedPtr<FJsonObject> Obj = AsObject(Entry);
				if (!Obj.IsValid())
				{
					continue;
				}
				FVehicleInfo Info;
				Info.Id = StringField(Obj, TEXT("id"));
				Info.Name = StringField(Obj, TEXT("name"));
				Info.Cls = StringField(Obj, TEXT("cls"));
				This->VehiclesCache.Add(Info);
			}
		}
	});

	GetJson(TEXT("/weather"), [Weak, CatalogReply](bool bOk, const TSharedPtr<FJsonObject>& Root)
	{
		TSharedPtr<FTestPlatformApi> This = CatalogReply();
		if (!This.IsValid())
		{
			return;
		}
		This->WeatherCache.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* Items = ArrayField(Root, TEXT("presets")))
		{
			for (const TSharedPtr<FJsonValue>& Entry : *Items)
			{
				const TSharedPtr<FJsonObject> Obj = AsObject(Entry);
				if (!Obj.IsValid())
				{
					continue;
				}
				FWeatherInfo Info;
				Info.Id = StringField(Obj, TEXT("id"));
				Info.Name = StringField(Obj, TEXT("name"));
				Info.Desc = StringField(Obj, TEXT("desc"));
				This->WeatherCache.Add(Info);
			}
		}

		// The synthetic "custom" preset and its knob schema. Everything the
		// slider panel shows (labels, units, ranges, ClearNoon defaults) comes
		// from here, so the numbers exist in exactly one place: the backend
		// catalogue. A knob the schema gives no range cannot be dragged, so it is
		// not offered -- it then simply stays at the backend's ClearNoon baseline.
		This->WeatherCustomCache = FWeatherCustomInfo();
		if (const TSharedPtr<FJsonObject> CustomObj = ObjectField(Root, TEXT("custom")))
		{
			This->WeatherCustomCache.Id = StringField(CustomObj, TEXT("id"));
			This->WeatherCustomCache.Name = StringField(CustomObj, TEXT("name"));
			if (This->WeatherCustomCache.Id.IsEmpty())
			{
				This->WeatherCustomCache.Id = TEXT("custom");
			}
			if (This->WeatherCustomCache.Name.IsEmpty())
			{
				This->WeatherCustomCache.Name = TEXT("自定义");
			}
			if (const TArray<TSharedPtr<FJsonValue>>* Params = ArrayField(CustomObj, TEXT("params")))
			{
				for (const TSharedPtr<FJsonValue>& Entry : *Params)
				{
					const TSharedPtr<FJsonObject> Obj = AsObject(Entry);
					if (!Obj.IsValid())
					{
						continue;
					}
					FWeatherParam Param;
					Param.Key = StringField(Obj, TEXT("key"));
					if (Param.Key.IsEmpty())
					{
						continue;
					}
					Param.Label = StringField(Obj, TEXT("label"));
					Param.Unit = StringField(Obj, TEXT("unit"));
					Param.Min = static_cast<float>(NumberField(Obj, TEXT("min"), 0.0));
					Param.Max = static_cast<float>(NumberField(Obj, TEXT("max"), 100.0));
					Param.Step = static_cast<float>(NumberField(Obj, TEXT("step"), 1.0));
					if (Param.Step <= 0.f)
					{
						Param.Step = 1.f;
					}
					Param.Default = static_cast<float>(NumberField(Obj, TEXT("default"), Param.Min));
					Param.bHasRange = HasField(Obj, TEXT("min")) && HasField(Obj, TEXT("max"))
						&& Param.Max > Param.Min;
					if (!Param.bHasRange)
					{
						continue;
					}
					This->WeatherCustomCache.Params.Add(Param);
				}
			}
		}
	});

	GetJson(TEXT("/traffic"), [Weak, CatalogReply](bool bOk, const TSharedPtr<FJsonObject>& Root)
	{
		TSharedPtr<FTestPlatformApi> This = CatalogReply();
		if (!This.IsValid())
		{
			return;
		}
		This->TrafficCache.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* Items = ArrayField(Root, TEXT("presets")))
		{
			for (const TSharedPtr<FJsonValue>& Entry : *Items)
			{
				const TSharedPtr<FJsonObject> Obj = AsObject(Entry);
				if (!Obj.IsValid())
				{
					continue;
				}
				FTrafficInfo Info;
				Info.Id = StringField(Obj, TEXT("id"));
				Info.Name = StringField(Obj, TEXT("name"));
				Info.Vehicles = static_cast<int32>(NumberField(Obj, TEXT("vehicles")));
				Info.Walkers = static_cast<int32>(NumberField(Obj, TEXT("walkers")));
				This->TrafficCache.Add(Info);
			}
		}
	});

	GetJson(TEXT("/algorithms"), [Weak, CatalogReply](bool bOk, const TSharedPtr<FJsonObject>& Root)
	{
		TSharedPtr<FTestPlatformApi> This = CatalogReply();
		if (!This.IsValid())
		{
			return;
		}
		// A failed request is not a schema change: leave both the cache and the
		// revision alone, so the panel keeps rendering the last good schema
		// instead of emptying the parameter block.
		if (!bOk)
		{
			return;
		}
		This->AlgoCache.Reset();
		if (const TArray<TSharedPtr<FJsonValue>>* Items = ArrayField(Root, TEXT("algorithms")))
		{
			for (const TSharedPtr<FJsonValue>& Entry : *Items)
			{
				const TSharedPtr<FJsonObject> Obj = AsObject(Entry);
				if (!Obj.IsValid())
				{
					continue;
				}
				FAlgoInfo Info;
				Info.Id = StringField(Obj, TEXT("id"));
				Info.Name = StringField(Obj, TEXT("name"));
				Info.Desc = StringField(Obj, TEXT("desc"));
				if (const TArray<TSharedPtr<FJsonValue>>* Params = ArrayField(Obj, TEXT("params")))
				{
					for (const TSharedPtr<FJsonValue>& ParamValue : *Params)
					{
						const TSharedPtr<FJsonObject> ParamObj = AsObject(ParamValue);
						if (!ParamObj.IsValid())
						{
							continue;
						}
						FAlgoParam Param;
						Param.Key = StringField(ParamObj, TEXT("key"));
						Param.Label = StringField(ParamObj, TEXT("label"));
						Param.Type = StringField(ParamObj, TEXT("type"));
						Param.Unit = StringField(ParamObj, TEXT("unit"));
						Param.Group = StringField(ParamObj, TEXT("group"));
						// min/max are optional in the schema: only a parameter that
						// carries both can be a slider. Absent, the row falls back to
						// a numeric read-only-ish stepper rather than inventing 0..100.
						Param.bHasRange = HasField(ParamObj, TEXT("min")) && HasField(ParamObj, TEXT("max"));
						Param.Min = static_cast<float>(NumberField(ParamObj, TEXT("min")));
						Param.Max = static_cast<float>(NumberField(ParamObj, TEXT("max"), 100.0));
						Param.Step = static_cast<float>(NumberField(ParamObj, TEXT("step"), 1.0));
						if (Param.Step <= 0.f)
						{
							Param.Step = 1.f;
						}
						if (Param.Type == TEXT("number"))
						{
							Param.NumberDefault = static_cast<float>(NumberField(ParamObj, TEXT("default")));
						}
						else if (Param.Type == TEXT("bool"))
						{
							bool bValue = false;
							if (ParamObj->TryGetBoolField(TEXT("default"), bValue))
							{
								Param.bBoolDefault = bValue;
							}
						}
						else
						{
							// enum / string / anything else string-shaped. A schema
							// may still put a number or bool in `default` for a type
							// this build does not know, so read whatever is there.
							if (!ParamObj->TryGetStringField(TEXT("default"), Param.StringDefault))
							{
								double NumberDefault = 0.0;
								bool bBoolValue = false;
								if (ParamObj->TryGetNumberField(TEXT("default"), NumberDefault))
								{
									Param.StringDefault = FString::Printf(TEXT("%g"),
										static_cast<float>(NumberDefault));
								}
								else if (ParamObj->TryGetBoolField(TEXT("default"), bBoolValue))
								{
									Param.StringDefault = bBoolValue ? TEXT("true") : TEXT("false");
								}
							}
						}
						// options are read for every type: an enum is not the only
						// type a future schema may attach them to.
						if (const TArray<TSharedPtr<FJsonValue>>* Options =
								ArrayField(ParamObj, TEXT("options")))
						{
							for (const TSharedPtr<FJsonValue>& OptionValue : *Options)
							{
								const TSharedPtr<FJsonObject> OptionObj = AsObject(OptionValue);
								if (!OptionObj.IsValid())
								{
									continue;
								}
								FAlgoOption Option;
								Option.Value = StringField(OptionObj, TEXT("value"));
								Option.Label = StringField(OptionObj, TEXT("label"));
								if (Option.Label.IsEmpty())
								{
									Option.Label = Option.Value;
								}
								Param.Options.Add(Option);
							}
						}
						Info.Params.Add(Param);
					}
				}
				This->AlgoCache.Add(Info);
			}
		}
		// Only an answer that parsed advances the revision: a failed request must
		// not look like a schema change, and the panel rebuilds on a bump.
		++This->AlgoCatalogRevision;
	});
}

// ---------------------------------------------------------------------- //
// health: is CARLA actually up?
// ---------------------------------------------------------------------- //
void FTestPlatformApi::LoadHealth(bool bForce)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	// A request issued before InvalidateCarlaState() belongs to a window in which
	// the probe could not tell anything (blocked simulator); drop it on arrival.
	const uint64 Epoch = HealthEpoch;

	GetJson(bForce ? TEXT("/health?force=true") : TEXT("/health"),
		[Weak, Epoch](bool bOk, const TSharedPtr<FJsonObject>& Root)
	{
		TSharedPtr<FTestPlatformApi> This = Weak.Pin();
		if (!This.IsValid())
		{
			return;
		}
		// Reachability is independent of the blocked-probe window below: an answer
		// (even one whose carla.connected must be discarded) proves run.py is up.
		This->bBackendAnswerKnown = true;
		This->bBackendResponding = bOk;
		// Every completed request is evidence about the backend process, including
		// a failed one (a ConnectionError is how a killed backend shows up).
		// Bumped before the epoch check so an answer discarded for the blocked
		// probe window still counts: the pending freeze verdict in TickRefresh
		// only needs to know that a fresh answer arrived and whether it was ok.
		++This->BackendAnswerSerialValue;
		if (Epoch != This->HealthEpoch)
		{
			return;
		}
		// /health carries {"carla": {"connected": bool, "host": ..., "port": ...}}.
		// Without that block the state stays unknown: a backend that answers with
		// the simulator closed must not be reported as a live CARLA connection.
		bool bConnected = false;
		const TSharedPtr<FJsonObject>* Carla = nullptr;
		if (bOk && Root.IsValid())
		{
			Root->TryGetObjectField(TEXT("carla"), Carla);
		}
		This->bCarlaKnown = Carla && (*Carla)->TryGetBoolField(TEXT("connected"), bConnected);
		This->bCarlaConnected = This->bCarlaKnown && bConnected;

		// The same block names the endpoint the backend really probes
		// (CARLA_HOST / CARLA_PORT). The top bar prints this, not a constant:
		// the state is measured there, so the address must be the same one.
		if (Carla && Carla->IsValid())
		{
			FString Host;
			double Port = 0.0;
			if ((*Carla)->TryGetStringField(TEXT("host"), Host) && !Host.IsEmpty() &&
				(*Carla)->TryGetNumberField(TEXT("port"), Port) && Port > 0.0 &&
				Port <= 65535.0)
			{
				This->CarlaProbeHost = Host;
				This->CarlaProbePort = static_cast<int32>(Port);
				This->bCarlaEndpointKnown = true;
			}
		}

		// Tick liveness lives in its own block, /health -> carla_rpc (see the
		// backend's carla_bridge.rpc_health). It is not under `carla` because
		// `carla.connected` describes the RPC endpoint, and a session can hold a
		// perfectly good connection while its world stops ticking -- that gap is
		// the whole point. `stalled` / `seconds_since_last_tick` are what the
		// operator needs after the fact; the live value alone is useless to a
		// panel that cannot paint during the stall (see RecordTickInterruption).
		const TSharedPtr<FJsonObject>* Rpc = nullptr;
		if (bOk && Root.IsValid())
		{
			Root->TryGetObjectField(TEXT("carla_rpc"), Rpc);
		}
		if (Rpc && Rpc->IsValid())
		{
			FString State;
			bool bStalled = false;
			// Both fields are required: a partial block must not read as healthy.
			This->bCarlaTickStateKnown =
				(*Rpc)->TryGetStringField(TEXT("tick_state"), State) &&
				(*Rpc)->TryGetBoolField(TEXT("stalled"), bStalled);
			This->CarlaTickState = State;
			This->bCarlaTickStalled = bStalled;

			double Seconds = 0.0;
			This->bHasSecondsSinceLastTick =
				(*Rpc)->TryGetNumberField(TEXT("seconds_since_last_tick"), Seconds);
			This->LastSecondsSinceLastTick = Seconds;

			double Period = 0.0;
			This->bHasExpectedTickPeriod =
				(*Rpc)->TryGetNumberField(TEXT("expected_tick_period"), Period);
			This->ExpectedTickPeriodSeconds = Period;

			double Threshold = 0.0;
			This->bHasTickStallThreshold =
				(*Rpc)->TryGetNumberField(TEXT("tick_stall_threshold"), Threshold);
			This->TickStallThresholdSeconds = Threshold;

			FString Reason;
			(*Rpc)->TryGetStringField(TEXT("reason"), Reason);
			This->TickStallReasonText = Reason;

			// Which carla session this block describes. Kept even when the tick
			// state itself is unreadable, so a load that swapped the session is
			// still visible to TickRefresh's freeze decision.
			FString SessionId;
			FString SessionState;
			This->bCarlaTickSessionKnown =
				(*Rpc)->TryGetStringField(TEXT("session_id"), SessionId) && !SessionId.IsEmpty();
			if (This->bCarlaTickSessionKnown)
			{
				This->CarlaTickSessionIdValue = SessionId;
				(*Rpc)->TryGetStringField(TEXT("session_state"), SessionState);
				This->CarlaTickSessionStateValue = SessionState;
			}

			// A stall seen by the backend is also a trace worth keeping: it covers
			// a hang that did not block this thread long enough to be measured
			// locally, and it is the only source while the panel is in a layout
			// where a session runs but no TickRefresh fired. It goes through the
			// backend entry point, which only raises the trace: the seconds are a
			// live counter that shrinks on recovery, so a later sample of the same
			// stall must never replace the freeze the panel measured end-to-end.
			if (This->bCarlaTickStalled && This->bHasSecondsSinceLastTick)
			{
				This->RecordTickInterruptionFromBackend(This->LastSecondsSinceLastTick);
			}
		}
	});
}

void FTestPlatformApi::RefreshBackendPortState()
{
	// Twice a second is plenty: the panel repaints at most once a frame, and the
	// socket table is a full system enumeration (a few hundred KB) -- cheap, but
	// not something to do on every tick.
	const double Now = FPlatformTime::Seconds();
	if (BackendPortValue != 0 && (Now - LastPortProbeAt) < 0.5)
	{
		return;
	}
	LastPortProbeAt = Now;
	if (BackendPortValue == 0)
	{
		// RootUrl() is fixed for the life of the process (a command-line
		// override), so the port is parsed once. A backend that is not on this
		// machine gets port 0: there is no local listener to ask about.
		BackendPortValue = IsLoopbackUrl(RootUrl()) ? PortOfUrl(RootUrl()) : 0;
	}
	if (BackendPortValue <= 0 || BackendPortValue > 65535)
	{
		BackendPortStateValue = EBackendPortState::Unknown;
		return;
	}
	bool bKnown = false;
	const bool bListening = IsPortListening(static_cast<uint16>(BackendPortValue), bKnown);
	BackendPortStateValue = !bKnown
		? EBackendPortState::Unknown
		: (bListening ? EBackendPortState::Listening : EBackendPortState::Closed);
}

void FTestPlatformApi::RecordTickInterruption(double Seconds)
{
	// Zero (or negative) would paint a chip that claims a break without one.
	if (Seconds <= 0.0)
	{
		return;
	}
	// The chip shows the most recent break: a panel-measured gap is a complete
	// measurement of one freeze (it has a start and an end), so it replaces the
	// number and the timestamp even when an earlier break was longer. D4 keeps
	// the largest since the last clear separately, for the tooltip.
	TickInterruptionSecondsValue = Seconds;
	bTickInterruptionKnown = true;
	TickInterruptionAtValue = FDateTime::Now();
	MaxTickInterruptionSecondsValue = FMath::Max(MaxTickInterruptionSecondsValue, Seconds);
	++TickTraceRevisionCounter;
}

void FTestPlatformApi::RecordTickInterruptionFromBackend(double Seconds)
{
	if (Seconds <= 0.0)
	{
		return;
	}
	// Only a larger sample may replace the trace. The value comes from a live
	// counter that shrinks on recovery, so the same stall is sampled many times
	// while it grows; replacing a 25 s panel measurement with a 6 s leftover
	// sample would erase the very freeze the operator needs to see.
	if (!bTickInterruptionKnown || Seconds > TickInterruptionSecondsValue)
	{
		RecordTickInterruption(Seconds);
	}
}

void FTestPlatformApi::ClearTickInterruption()
{
	if (!bTickInterruptionKnown)
	{
		return;
	}
	bTickInterruptionKnown = false;
	TickInterruptionSecondsValue = 0.0;
	MaxTickInterruptionSecondsValue = 0.0;
	++TickTraceRevisionCounter;
}

void FTestPlatformApi::InvalidateCarlaState()
{
	// Bumping the epoch also drops answers already in flight (see LoadHealth).
	++HealthEpoch;
	bCarlaKnown = false;
	bCarlaConnected = false;
}

void FTestPlatformApi::SelectMap(const FString& MapId)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	GetJson(FString::Printf(TEXT("/maps/%s/routes"), *MapId),
		[Weak, MapId](bool bOk, const TSharedPtr<FJsonObject>& Root)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (!This.IsValid() || !Root.IsValid())
			{
				return;
			}
			TArray<FMapPreset> Presets;
			if (const TArray<TSharedPtr<FJsonValue>>* Items = ArrayField(Root, TEXT("presets")))
			{
				for (const TSharedPtr<FJsonValue>& Entry : *Items)
				{
					const TSharedPtr<FJsonObject> Obj = AsObject(Entry);
					if (!Obj.IsValid())
					{
						continue;
					}
					FMapPreset Preset;
					Preset.Id = StringField(Obj, TEXT("id"));
					Preset.Name = StringField(Obj, TEXT("name"));
					Preset.Kind = StringField(Obj, TEXT("kind"));
					Preset.LengthKm = static_cast<float>(NumberField(Obj, TEXT("length_km")));
					Preset.Waypoints = static_cast<int32>(NumberField(Obj, TEXT("waypoints")));
					Presets.Add(Preset);
				}
			}
			if (Presets.Num() > 0)
			{
				This->PresetsByMap.Add(MapId, Presets);
			}
		});
}

const FMapInfo* FTestPlatformApi::FindMap(const FString& MapId) const
{
	return MapsCache.FindByPredicate([&MapId](const FMapInfo& Info) { return Info.Id == MapId; });
}

const TArray<FMapPreset>& FTestPlatformApi::PresetsFor(const FString& MapId) const
{
	if (const TArray<FMapPreset>* Presets = PresetsByMap.Find(MapId))
	{
		return *Presets;
	}
	static const TArray<FMapPreset> Empty;
	return Empty;
}

const FAlgoInfo* FTestPlatformApi::SelectedAlgorithm(const FString& AlgoId) const
{
	return AlgoCache.FindByPredicate([&AlgoId](const FAlgoInfo& Info) { return Info.Id == AlgoId; });
}

// ---------------------------------------------------------------------- //
// session lifecycle
// ---------------------------------------------------------------------- //
FString FTestPlatformApi::BuildAlgorithmJson(const FPlatformSelection& Selection) const
{
	const FString Algo = Selection.AlgoId.IsEmpty()
		? TEXT("carla.behavior") : Selection.AlgoId;

	// The parameter block is emitted straight from the selected algorithm's
	// schema: one key per declared parameter, in declaration order, with the
	// schema default wherever the user has not touched the control. No
	// parameter name appears here, so a new algorithm or parameter needs no
	// C++ change.
	FString ParamsJson = TEXT("{");
	bool bFirstParam = true;
	if (const FAlgoInfo* Selected = SelectedAlgorithm(Algo))
	{
		for (const FAlgoParam& Param : Selected->Params)
		{
			if (Param.Key.IsEmpty())
			{
				continue; // nothing to send it under
			}
			const FAlgoParamValue Value = ResolveAlgoParamValue(Param, Selection.AlgoParams);
			FString Encoded;
			if (Param.Type == TEXT("number"))
			{
				Encoded = JsonNumber(Value.Number);
			}
			else if (Param.Type == TEXT("bool"))
			{
				Encoded = Value.bBool ? TEXT("true") : TEXT("false");
			}
			else
			{
				// enum / string / any unknown type: the schema default verbatim,
				// never dropped and never guessed at.
				Encoded = JsonString(Value.StringValue);
			}
			ParamsJson += FString::Printf(TEXT("%s%s:%s"),
				bFirstParam ? TEXT("") : TEXT(","), *JsonString(Param.Key), *Encoded);
			bFirstParam = false;
		}
	}
	ParamsJson += TEXT("}");

	return FString::Printf(TEXT("{\"id\":%s,\"params\":%s}"), *JsonString(Algo), *ParamsJson);
}

FString FTestPlatformApi::BuildEgoJson(const FPlatformSelection& Selection, bool bIncludeSpawn) const
{
	const FString Ego = Selection.EgoBlueprint.IsEmpty()
		? TEXT("vehicle.tesla.model3") : Selection.EgoBlueprint;
	const FEgoCustomConfig& C = Selection.EgoCustom;

	FString Out = FString::Printf(TEXT("{\"blueprint\":%s"), *JsonString(Ego));
	if (bIncludeSpawn)
	{
		Out += TEXT(",\"spawn\":{\"mode\":\"route_start\"}");
	}
	// Always emit "custom" (even when reset to stock / 原厂均衡) so POST /sessions/.../ego
	// explicitly clears previous paint/lights/doors/physics instead of keeping prev_custom.
	{
		static const TCHAR* const LightNames[11] = {
			TEXT("Position"), TEXT("LowBeam"), TEXT("HighBeam"), TEXT("Brake"),
			TEXT("LeftBlinker"), TEXT("RightBlinker"), TEXT("Reverse"), TEXT("Fog"),
			TEXT("Interior"), TEXT("Special1"), TEXT("Special2")
		};
		static const TCHAR* const DoorNames[4] = {
			TEXT("FL"), TEXT("FR"), TEXT("RL"), TEXT("RR")
		};

		FString Custom = TEXT("{");
		bool bFirst = true;
		auto Sep = [&]() -> const TCHAR*
		{
			const TCHAR* S = bFirst ? TEXT("") : TEXT(",");
			bFirst = false;
			return S;
		};

		if (C.bUseCustomColor)
		{
			const FString Rgb = FString::Printf(TEXT("%d,%d,%d"),
				C.PaintColor.R, C.PaintColor.G, C.PaintColor.B);
			Custom += FString::Printf(TEXT("%s\"color\":%s"), Sep(), *JsonString(Rgb));
		}

		// Always emit lights & doors arrays so turning all off / resetting to stock clears live state
		{
			FString LightsArr = TEXT("[");
			bool bFL = true;
			for (int32 i = 0; i < 11; ++i)
			{
				if ((C.LightMask & (1u << i)) != 0)
				{
					LightsArr += FString::Printf(TEXT("%s%s"), bFL ? TEXT("") : TEXT(","), *JsonString(LightNames[i]));
					bFL = false;
				}
			}
			LightsArr += TEXT("]");
			Custom += FString::Printf(TEXT("%s\"lights\":%s"), Sep(), *LightsArr);
		}
		{
			FString DoorsArr = TEXT("[");
			bool bFD = true;
			for (int32 i = 0; i < 4; ++i)
			{
				if ((C.DoorMask & (1u << i)) != 0)
				{
					DoorsArr += FString::Printf(TEXT("%s%s"), bFD ? TEXT("") : TEXT(","), *JsonString(DoorNames[i]));
					bFD = false;
				}
			}
			DoorsArr += TEXT("]");
			Custom += FString::Printf(TEXT("%s\"doors\":%s"), Sep(), *DoorsArr);
		}

		Custom += FString::Printf(TEXT("%s\"preview_steer_deg\":%s"), Sep(), *JsonNumber(C.PreviewSteerDeg));

		if (C.bCustomPhysics)
		{
			Custom += FString::Printf(
				TEXT("%s\"physics\":{\"max_torque\":%s,\"max_rpm\":%s,\"differential_type\":%d,")
				TEXT("\"front_rear_split\":%s,\"use_automatic_gears\":%s,\"final_ratio\":%s,")
				TEXT("\"gear_change_time\":%s,\"mass\":%s,\"drag_coefficient\":%s,")
				TEXT("\"downforce_coefficient\":%s,\"center_of_mass_x\":%s,\"center_of_mass_z\":%s,")
				TEXT("\"friction_multiplier\":%s,\"max_steer_angle\":%s,\"max_brake_torque\":%s,")
				TEXT("\"abs_enabled\":%s,\"traction_control_enabled\":%s,\"use_sweep_wheel_collision\":%s}"),
				Sep(),
				*JsonNumber(C.MaxTorque), *JsonNumber(C.MaxRPM), C.DifferentialType,
				*JsonNumber(C.FrontRearSplit), C.bUseAutomaticGears ? TEXT("true") : TEXT("false"),
				*JsonNumber(C.FinalRatio), *JsonNumber(C.GearChangeTime),
				*JsonNumber(C.Mass), *JsonNumber(C.DragCoefficient),
				*JsonNumber(C.DownforceCoefficient), *JsonNumber(C.CenterOfMassX), *JsonNumber(C.CenterOfMassZ),
				*JsonNumber(C.FrictionMultiplier), *JsonNumber(C.MaxSteerAngle), *JsonNumber(C.MaxBrakeTorque),
				C.bAbsEnabled ? TEXT("true") : TEXT("false"),
				C.bTractionControlEnabled ? TEXT("true") : TEXT("false"),
				C.bUseSweepWheelCollision ? TEXT("true") : TEXT("false"));
		}

		Custom += FString::Printf(
			TEXT("%s\"attributes\":{\"sticky_control\":%s,\"terramechanics\":%s,")
			TEXT("\"ros2_ackermann_control\":%s,\"ros2_autoware_control\":%s}"),
			Sep(),
			C.bStickyControl ? TEXT("true") : TEXT("false"),
			C.bTerramechanics ? TEXT("true") : TEXT("false"),
			C.bRos2Ackermann ? TEXT("true") : TEXT("false"),
			C.bRos2Autoware ? TEXT("true") : TEXT("false"));

		if (C.bCustomAckermann)
		{
			Custom += FString::Printf(
				TEXT("%s\"ackermann\":{\"speed_kp\":%s,\"speed_ki\":%s,\"speed_kd\":%s,")
				TEXT("\"accel_kp\":%s,\"accel_ki\":%s,\"accel_kd\":%s}"),
				Sep(),
				*JsonNumber(C.SpeedKp), *JsonNumber(C.SpeedKi), *JsonNumber(C.SpeedKd),
				*JsonNumber(C.AccelKp), *JsonNumber(C.AccelKi), *JsonNumber(C.AccelKd));
		}

		Custom += TEXT("}");
		Out += FString::Printf(TEXT(",\"custom\":%s"), *Custom);
	}
	Out += TEXT("}");
	return Out;
}

FString FTestPlatformApi::BuildConfigJson(const FPlatformSelection& Selection) const
{
	const FMapInfo* Map = FindMap(Selection.MapId);
	FString RouteJson = TEXT("{\"source\":\"preset\",\"preset_id\":\"loop\"}");
	if (!Selection.RoutePresetId.IsEmpty())
	{
		RouteJson = FString::Printf(
			TEXT("{\"source\":\"preset\",\"preset_id\":%s}"), *JsonString(Selection.RoutePresetId));
	}
	else if (Map && Map->Presets.Num() > 0)
	{
		RouteJson = FString::Printf(
			TEXT("{\"source\":\"preset\",\"preset_id\":%s}"), *JsonString(Map->Presets[0].Id));
	}

	const FString Weather = Selection.WeatherId.IsEmpty()
		? TEXT("ClearNoon") : Selection.WeatherId;
	const FString Traffic = Selection.TrafficId.IsEmpty()
		? TEXT("light") : Selection.TrafficId;

	// The custom block travels with the weather preset and nowhere else: after a
	// switch back to a named preset the selection's knob map is empty (see
	// FPlatformSelection::WeatherCustomParams), so this can only carry the values
	// the user is actually looking at.
	FString WeatherJson = FString::Printf(TEXT("{\"preset\":%s"), *JsonString(Weather));
	if (Selection.WeatherCustomParams.Num() > 0)
	{
		WeatherJson += FString::Printf(TEXT(",\"custom\":%s"),
			*CustomWeatherJson(Selection.WeatherCustomParams));
	}
	WeatherJson += TEXT("}");

	return FString::Printf(
		TEXT("{\"schema_version\":1,\"map\":%s,")
		TEXT("\"ego\":%s,")
		TEXT("\"route\":%s,")
		TEXT("\"weather\":%s,")
		TEXT("\"traffic\":{\"preset\":%s,\"autopilot\":true,\"seed\":20261126},")
		TEXT("\"algorithm\":%s,")
		TEXT("\"run\":{\"sync_mode\":true,\"fixed_delta_seconds\":0.05,\"record\":true,")
		TEXT("\"export\":{\"metrics_csv\":true,\"events_json\":true,\"config_json\":true},")
		TEXT("\"max_duration_s\":300}}"),
		*JsonString(Selection.MapId),
		*BuildEgoJson(Selection, true),
		*RouteJson,
		*WeatherJson,
		*JsonString(Traffic),
		*BuildAlgorithmJson(Selection));
}

FSessionStatus FTestPlatformApi::ParseStatus(const TSharedPtr<FJsonObject>& Root)
{
	FSessionStatus Status;
	if (!Root.IsValid())
	{
		return Status;
	}
	Status.bValid = true;
	Status.Id = StringField(Root, TEXT("id"));
	Status.State = StringField(Root, TEXT("state"));
	if (Status.State.IsEmpty())
	{
		Status.State = TEXT("none");
	}
	Status.Error = StringField(Root, TEXT("error"));
	Status.MapId = StringField(Root, TEXT("map"));
	Status.Tick = static_cast<int32>(NumberField(Root, TEXT("tick")));
	Status.Events = static_cast<int32>(NumberField(Root, TEXT("events")));
	Status.TrafficCount = static_cast<int32>(NumberField(Root, TEXT("traffic")));
	Status.WalkerCount = static_cast<int32>(NumberField(Root, TEXT("walkers")));
	Status.SimTime = static_cast<float>(NumberField(Root, TEXT("sim_time")));
	Status.MaxDurationS = static_cast<float>(NumberField(Root, TEXT("max_duration_s")));
	bool bArrivedFlag = false;
	Status.bArrived = Root->TryGetBoolField(TEXT("arrived"), bArrivedFlag) && bArrivedFlag;
	Status.StopReason = StringField(Root, TEXT("stop_reason"));
	Status.OutputDir = StringField(Root, TEXT("output_dir"));
	const TSharedPtr<FJsonObject>* RouteObj = nullptr;
	if (Root->TryGetObjectField(TEXT("route"), RouteObj) && RouteObj && RouteObj->IsValid())
	{
		const TSharedPtr<FJsonObject>* PlanObj = nullptr;
		if ((*RouteObj)->TryGetObjectField(TEXT("plan"), PlanObj) && PlanObj && PlanObj->IsValid())
		{
			Status.PlanLengthM = static_cast<float>(NumberField(*PlanObj, TEXT("length_m")));
		}
	}

	// The clock the session is really running at (see FSessionStatus): parsed
	// here too so every caller sees the same truth as the /sessions/current poll.
	bool bSyncMode = false;
	Status.bSyncMode = Root->TryGetBoolField(TEXT("sync_mode"), bSyncMode) && bSyncMode;
	bool bSyncLost = false;
	Status.bSyncLost = Root->TryGetBoolField(TEXT("sync_lost"), bSyncLost) && bSyncLost;
	Status.FixedDelta = static_cast<float>(NumberField(Root, TEXT("fixed_delta")));
	// The measured rate, not the step: a degraded preview keeps its small fixed
	// delta and only lengthens the tick interval, and a host that cannot keep up
	// runs several times below the rate it asked for (see FSessionStatus::TickHz).
	// 0 when the backend is older and does not send it, or before the first
	// measurement window has closed.
	Status.TickHz = static_cast<float>(NumberField(Root, TEXT("tick_hz")));
	// Whether the number above is measured or is the target standing in for a
	// measurement that has not closed its window yet (see ETestPlatformTickRate).
	// A backend that does not send the flag leaves this Unknown, and the chip
	// keeps its old fallback to 1/FixedDelta.
	bool bTickHzMeasured = false;
	if (Root->TryGetBoolField(TEXT("tick_hz_measured"), bTickHzMeasured))
	{
		Status.TickRate = bTickHzMeasured ? ETestPlatformTickRate::Measured
		                                  : ETestPlatformTickRate::Measuring;
	}
	// What the backend is aiming at, so the chip can print both when they
	// disagree instead of silently repeating the target.
	Status.TargetTickHz = static_cast<float>(NumberField(Root, TEXT("target_tick_hz")));
	Status.SyncLostDetail = StringField(Root, TEXT("sync_lost_detail"));

	const TSharedPtr<FJsonObject>* Ego = nullptr;
	if (Root->TryGetObjectField(TEXT("ego"), Ego) && Ego && Ego->IsValid())
	{
		Status.SpeedKmh = static_cast<float>(NumberField(*Ego, TEXT("speed_kmh")));
		const TSharedPtr<FJsonObject>* Ctrl = nullptr;
		if ((*Ego)->TryGetObjectField(TEXT("control"), Ctrl) && Ctrl && Ctrl->IsValid())
		{
			Status.Throttle = static_cast<float>(NumberField(*Ctrl, TEXT("throttle")));
			Status.Brake = static_cast<float>(NumberField(*Ctrl, TEXT("brake")));
			Status.Steer = static_cast<float>(NumberField(*Ctrl, TEXT("steer")));
			Status.Gear = static_cast<int32>(NumberField(*Ctrl, TEXT("gear")));
		}
	}
	return Status;
}

void FTestPlatformApi::CreateSession(const FPlatformSelection& Selection, FStatusCallback Done)
{
	const FString Body = BuildConfigJson(Selection);
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	PostJson(TEXT("/sessions"), Body,
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root, const FString& Error)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (This.IsValid() && !bOk)
			{
				This->LastError = Error;
			}
			if (Done)
			{
				Done(bOk, ParseStatus(Root), Error);
			}
		});
}

void FTestPlatformApi::PreviewSession(const FString& SessionId, FStatusCallback Done)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	PostJson(FString::Printf(TEXT("/sessions/%s/preview"), *SessionId), FString(),
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root, const FString& Error)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (This.IsValid() && !bOk)
			{
				This->LastError = Error;
			}
			if (Done)
			{
				Done(bOk, ParseStatus(Root), Error);
			}
		});
}

void FTestPlatformApi::StartSession(const FString& SessionId, FStatusCallback Done)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	PostJson(FString::Printf(TEXT("/sessions/%s/start"), *SessionId), FString(),
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root, const FString& Error)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (This.IsValid() && !bOk)
			{
				This->LastError = Error;
			}
			if (Done)
			{
				Done(bOk, ParseStatus(Root), Error);
			}
		});
}

void FTestPlatformApi::PauseSession(const FString& SessionId, FStatusCallback Done)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	PostJson(FString::Printf(TEXT("/sessions/%s/pause"), *SessionId), FString(),
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root, const FString& Error)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (This.IsValid() && !bOk)
			{
				This->LastError = Error;
			}
			if (Done)
			{
				Done(bOk, ParseStatus(Root), Error);
			}
		});
}

void FTestPlatformApi::ResumeSession(const FString& SessionId, FStatusCallback Done)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	PostJson(FString::Printf(TEXT("/sessions/%s/resume"), *SessionId), FString(),
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root, const FString& Error)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (This.IsValid() && !bOk)
			{
				This->LastError = Error;
			}
			if (Done)
			{
				Done(bOk, ParseStatus(Root), Error);
			}
		});
}

void FTestPlatformApi::StopSession(const FString& SessionId, FStatusCallback Done)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	PostJson(FString::Printf(TEXT("/sessions/%s/stop"), *SessionId), FString(),
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root, const FString& Error)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (This.IsValid() && !bOk)
			{
				This->LastError = Error;
			}
			if (Done)
			{
				Done(bOk, ParseStatus(Root), Error);
			}
		});
}

void FTestPlatformApi::FetchEvents(const FString& SessionId, FEventsCallback Done)
{
	if (SessionId.IsEmpty())
	{
		if (Done) { Done(false, TArray<FSessionEventItem>(), TEXT("empty session id")); }
		return;
	}
	GetJson(FString::Printf(TEXT("/sessions/%s/events.json"), *SessionId),
		[Done](bool bOk, const TSharedPtr<FJsonObject>& Root)
		{
			TArray<FSessionEventItem> Items;
			if (bOk && Root.IsValid())
			{
				const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
				if (Root->TryGetArrayField(TEXT("events"), Arr) && Arr != nullptr)
				{
					Items.Reserve(Arr->Num());
					for (const TSharedPtr<FJsonValue>& Val : *Arr)
					{
						if (!Val.IsValid() || Val->Type != EJson::Object) { continue; }
						const TSharedPtr<FJsonObject> Obj = Val->AsObject();
						if (!Obj.IsValid()) { continue; }
						FSessionEventItem Item;
						Item.Type = StringField(Obj, TEXT("type"));
						if (Item.Type.IsEmpty()) { Item.Type = StringField(Obj, TEXT("kind")); }
						Item.SimTime = static_cast<float>(NumberField(Obj, TEXT("sim_time")));
						if (Item.SimTime <= 0.f) { Item.SimTime = static_cast<float>(NumberField(Obj, TEXT("t"))); }
						Item.Severity = StringField(Obj, TEXT("severity"));
						Item.Detail = StringField(Obj, TEXT("detail"));
						if (Item.Detail.IsEmpty()) { Item.Detail = StringField(Obj, TEXT("message")); }
						if (Item.Detail.IsEmpty()) { Item.Detail = StringField(Obj, TEXT("other_actor")); }
						Items.Add(MoveTemp(Item));
					}
				}
			}
			if (Done)
			{
				Done(bOk, Items, bOk ? FString() : TEXT("failed to fetch events"));
			}
		});
}

void FTestPlatformApi::FetchCurrent(FStatusCallback Done)
{
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	GetJson(TEXT("/sessions/current"),
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root)
		{
			if (Done)
			{
				Done(bOk, ParseStatus(Root), FString());
			}
		});
}


void FTestPlatformApi::PreviewMap(const FPlatformSelection& Selection, FStatusCallback Done)
{
	const FString Body = BuildConfigJson(Selection);
	TWeakPtr<FTestPlatformApi> Weak = AsShared();
	PostJson(TEXT("/sessions/preview_map"), Body,
		[Weak, Done](bool bOk, const TSharedPtr<FJsonObject>& Root, const FString& Error)
		{
			TSharedPtr<FTestPlatformApi> This = Weak.Pin();
			if (This.IsValid() && !bOk)
			{
				This->LastError = Error;
			}
			if (Done)
			{
				Done(bOk, ParseStatus(Root), Error);
			}
		});
}

void FTestPlatformApi::FetchBytes(const FString& Path,
	TFunction<void(bool, const TArray<uint8>&)> Done)
{
	const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(RootUrl() + Path);
	Request->SetVerb(TEXT("GET"));
	Request->SetTimeout(20.f);
	Request->OnProcessRequestComplete().BindLambda(
		[Done](FHttpRequestPtr, FHttpResponsePtr Response, bool bOk)
		{
			TArray<uint8> Bytes;
			const bool bHttpOk = bOk && Response.IsValid() &&
				Response->GetResponseCode() >= 200 && Response->GetResponseCode() < 300;
			if (bHttpOk)
			{
				Bytes = Response->GetContent();
			}
			if (Done)
			{
				Done(bHttpOk, Bytes);
			}
		});
	Request->ProcessRequest();
}

void FTestPlatformApi::SetWeather(const FString& SessionId, const FString& Preset,
	FSimpleCallback Done)
{
	// No custom block: the backend keeps whatever custom block it already
	// stored and simply applies the named preset on top of it.
	SetWeather(SessionId, Preset, TMap<FString, float>(), Done);
}

void FTestPlatformApi::SetWeather(const FString& SessionId, const FString& Preset,
	const TMap<FString, float>& Custom, FSimpleCallback Done)
{
	FString Body = FString::Printf(TEXT("{\"preset\":%s"), *JsonString(Preset));
	if (Custom.Num() > 0)
	{
		Body += FString::Printf(TEXT(",\"custom\":%s"), *CustomWeatherJson(Custom));
	}
	Body += TEXT("}");
	PostJson(FString::Printf(TEXT("/sessions/%s/weather"), *SessionId), Body,
		[Done](bool bOk, const TSharedPtr<FJsonObject>&, const FString& Error)
		{
			if (Done)
			{
				Done(bOk, Error);
			}
		});
}

void FTestPlatformApi::SetAlgorithm(const FString& SessionId,
	const FPlatformSelection& Selection, FSimpleCallback Done)
{
	PostJson(FString::Printf(TEXT("/sessions/%s/algorithm"), *SessionId),
		BuildAlgorithmJson(Selection),
		[Done](bool bOk, const TSharedPtr<FJsonObject>&, const FString& Error)
		{
			if (Done)
			{
				Done(bOk, Error);
			}
		});
}

void FTestPlatformApi::SetEgo(const FString& SessionId, const FPlatformSelection& Selection,
	FSimpleCallback Done)
{
	PostJson(FString::Printf(TEXT("/sessions/%s/ego"), *SessionId),
		BuildEgoJson(Selection, false),
		[Done](bool bOk, const TSharedPtr<FJsonObject>&, const FString& Error)
		{
			if (Done)
			{
				Done(bOk, Error);
			}
		});
}

void FTestPlatformApi::SetRoute(const FString& SessionId, bool bVisible,
	bool bApplyVisible, const FString& PresetId, FSimpleCallback Done)
{
	FString Body = TEXT("{");
	if (!PresetId.IsEmpty())
	{
		Body += FString::Printf(TEXT("\"preset_id\":\"%s\""), *PresetId);
	}
	if (bApplyVisible)
	{
		if (Body.Len() > 1)
		{
			Body += TEXT(",");
		}
		Body += FString::Printf(TEXT("\"visible\":%s"),
			bVisible ? TEXT("true") : TEXT("false"));
	}
	Body += TEXT("}");
	PostJson(FString::Printf(TEXT("/sessions/%s/route"), *SessionId), Body,
		[Done](bool bOk, const TSharedPtr<FJsonObject>&, const FString& Error)
		{
			if (Done)
			{
				Done(bOk, Error);
			}
		});
}

void FTestPlatformApi::SetRouteRenderer(const FString& Renderer, FSimpleCallback Done)
{
	// Only the renderer field: POST /route/width applies a patch, so sending one
	// key leaves the width setting exactly as the operator left it.
	const FString Body = FString::Printf(TEXT("{\"renderer\":\"%s\"}"), *Renderer);
	PostJson(TEXT("/route/width"), Body,
		[Done](bool bOk, const TSharedPtr<FJsonObject>&, const FString& Error)
		{
			if (Done)
			{
				Done(bOk, Error);
			}
		});
}

void FTestPlatformApi::SetRacingLineWidth(float WidthM, const FString& Mode, FSimpleCallback Done)
{
	// Two fields, one patch: the world width the operator set and the formula
	// that decides it. Only these keys are sent, so the hint band's own width
	// (and its mode) stay exactly as they were.
	const FString Body = FString::Printf(
		TEXT("{\"racing_width_m\":%.3f,\"racing_width_mode\":\"%s\"}"),
		WidthM, *Mode);
	PostJson(TEXT("/route/width"), Body,
		[Done](bool bOk, const TSharedPtr<FJsonObject>&, const FString& Error)
		{
			if (Done)
			{
				Done(bOk, Error);
			}
		});
}

void FTestPlatformApi::SetRouteViewRect(const FVector4& Rect, const FVector2D& ViewportPx,
	FSimpleCallback Done)
{
	// Both halves of the measurement travel together: the rect is normalized, so
	// on its own it does not say how many pixels it covers, and the backend's fit
	// is a pixel computation. Sending only the rect would make a 1280 capture and
	// a 1920 capture frame the route differently for no reason.
	const FString Body = FString::Printf(
		TEXT("{\"x\":%.5f,\"y\":%.5f,\"w\":%.5f,\"h\":%.5f,")
		TEXT("\"viewport_px\":[%.0f,%.0f]}"),
		Rect.X, Rect.Y, Rect.Z, Rect.W, ViewportPx.X, ViewportPx.Y);
	PostJson(TEXT("/route/view_rect"), Body,
		[Done](bool bOk, const TSharedPtr<FJsonObject>&, const FString& Error)
		{
			if (Done)
			{
				Done(bOk, Error);
			}
		});
}

void FTestPlatformApi::FetchPlan(const FString& SessionId, FPlanCallback Done)
{
	GetJson(FString::Printf(TEXT("/sessions/%s/plan.json"), *SessionId),
		[Done](bool bOk, const TSharedPtr<FJsonObject>& Root)
		{
			TArray<FVector> Points;
			FString Error;
			if (!bOk || !Root.IsValid())
			{
				Error = TEXT("后端没有返回路线数据");
			}
			else
			{
				const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
				if (!Root->TryGetArrayField(TEXT("points"), Array) || Array == nullptr)
				{
					Error = TEXT("plan.json 里没有 points");
				}
				else
				{
					Points.Reserve(Array->Num());
					for (const TSharedPtr<FJsonValue>& Value : *Array)
					{
						const TSharedPtr<FJsonObject> Point =
							Value.IsValid() ? Value->AsObject() : nullptr;
						if (!Point.IsValid())
						{
							continue;
						}
						double X = 0.0;
						double Y = 0.0;
						double Z = 0.0;
						if (!Point->TryGetNumberField(TEXT("x"), X) ||
							!Point->TryGetNumberField(TEXT("y"), Y))
						{
							continue;
						}
						// Optional: a plan point without z sits on the road anyway,
						// and the hint lifts itself off the surface.
						Point->TryGetNumberField(TEXT("z"), Z);
						// CARLA metres -> world centimetres (see FetchPlan's comment).
						Points.Add(FVector(X * 100.0, Y * 100.0, Z * 100.0));
					}
					if (Points.Num() < 2)
					{
						Error = FString::Printf(
							TEXT("plan.json 只有 %d 个点"), Points.Num());
					}
				}
			}
			if (Done)
			{
				Done(bOk && Error.IsEmpty(), Points, Error);
			}
		});
}
